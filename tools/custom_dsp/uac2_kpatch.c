/*
 * Runtime, reversible kernel patch for Sony NW-A40/A50 (Linux 3.10.26 f_uac2.c)
 * fixing macOS CoreAudio UAC2 cross-sample-rate deadlock and 3-second stall.
 *
 * Root causes in stock kernel f_uac2.c (verified against /proc/kallsyms):
 *   1. afunc_setup +0x180 (0xc0535034): SET_CUR(CS_SAM_FREQ_CONTROL) clears
 *      agdev->p_prm.ep_enabled = 0, causing agdev_iso_complete() to drop active
 *      ISO OUT requests without re-queuing them when macOS switches rate.
 *   2. afunc_setup +0x224 (0xc05350d8) & +0x314 (0xc05351c8): GET_CUR for
 *      CS_CLOCK_VALID_CONTROL and CS_SAM_FREQ_CONTROL falsely set ep_enabled = 1
 *      while alt == 0, causing the next afunc_set_alt(alt != 0) to skip enabling
 *      ep_out and queuing ISO requests ("ignore queue with same requet again").
 *   3. uac2_set_complete +0x44 (0xc0535228): treats struct usb_request *req as
 *      struct audio_dev *agdev, reading req+0x21c and corrupting req+0x1cc.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define UAC2_PHYS_PAGE     0x80535000UL
#define UAC2_PAGE_SIZE     4096U
#define KALLSYMS_AFUNC     "c0534eb4 t afunc_setup"
#define KALLSYMS_SETCOMP   "c05351e4 t uac2_set_complete"

typedef struct {
    unsigned int offset;
    uint32_t stock;
    uint32_t patched;
    const char *label;
} kpatch_entry_t;

static const kpatch_entry_t k_patches[] = {
    { 0x034U, 0xe5c02200U, 0xe1a00000U, "afunc_setup SET_CUR ep_enabled=0 -> nop" },
    { 0x0d8U, 0xe5c02200U, 0xe1a00000U, "afunc_setup GET_CUR clk_valid ep_enabled=1 -> nop" },
    { 0x1c8U, 0xe5c03200U, 0xe1a00000U, "afunc_setup GET_CUR sam_freq ep_enabled=1 -> nop" },
    { 0x228U, 0xe3a05f87U, 0xea000004U, "uac2_set_complete bogus req+0x1cc -> b epilogue" },
};

static int parse_u32_env(const char *val, unsigned long *out) {
    unsigned long acc = 0;
    unsigned int base = 10;
    const char *p = val;
    if (!val || !val[0]) {
        return 0;
    }
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        base = 16;
        p += 2;
    }
    if (!*p) {
        return 0;
    }
    while (*p) {
        unsigned int d;
        if (*p >= '0' && *p <= '9') {
            d = (unsigned int)(*p - '0');
        } else if (base == 16 && *p >= 'a' && *p <= 'f') {
            d = (unsigned int)(*p - 'a' + 10);
        } else if (base == 16 && *p >= 'A' && *p <= 'F') {
            d = (unsigned int)(*p - 'A' + 10);
        } else {
            return 0;
        }
        acc = acc * base + d;
        p++;
    }
    *out = acc;
    return 1;
}

static int verify_kallsyms(const char *path) {
    FILE *fp = fopen(path, "r");
    char line[256];
    int found_afunc = 0;
    int found_setcomp = 0;

    if (!fp) {
        fprintf(stderr, "uac2_kpatch: cannot open %s: %s\n", path, strerror(errno));
        return 0;
    }
    while (fgets(line, (int)sizeof(line), fp)) {
        if (!found_afunc && strstr(line, KALLSYMS_AFUNC) != NULL) {
            found_afunc = 1;
        }
        if (!found_setcomp && strstr(line, KALLSYMS_SETCOMP) != NULL) {
            found_setcomp = 1;
        }
        if (found_afunc && found_setcomp) {
            break;
        }
    }
    fclose(fp);
    if (!found_afunc || !found_setcomp) {
        fprintf(stderr, "uac2_kpatch: kernel symbol fingerprint mismatch in %s\n", path);
        return 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    enum { MODE_APPLY, MODE_CHECK, MODE_REVERT } mode = MODE_APPLY;
    const char *kallsyms_path = getenv("UAC2_KPATCH_KALLSYMS");
    const char *mem_path = getenv("UAC2_KPATCH_MEM");
    const char *off_env = getenv("UAC2_KPATCH_OFFSET");
    unsigned long phys_page = UAC2_PHYS_PAGE;
    size_t count = sizeof(k_patches) / sizeof(k_patches[0]);
    size_t i;
    int fd;
    int open_flags;
    int prot;
    void *map;
    volatile uint32_t *words;
    int all_stock = 1;
    int all_patched = 1;

    if (argc == 2) {
        if (strcmp(argv[1], "--check") == 0) {
            mode = MODE_CHECK;
        } else if (strcmp(argv[1], "--revert") == 0) {
            mode = MODE_REVERT;
        } else {
            fprintf(stderr, "Usage: %s [--check|--revert]\n", argv[0]);
            return 2;
        }
    } else if (argc > 2) {
        fprintf(stderr, "Usage: %s [--check|--revert]\n", argv[0]);
        return 2;
    }

    if (!kallsyms_path || !kallsyms_path[0]) {
        kallsyms_path = "/proc/kallsyms";
    }
    if (!mem_path || !mem_path[0]) {
        mem_path = "/dev/mem";
    }
    if (off_env && off_env[0] && !parse_u32_env(off_env, &phys_page)) {
        fprintf(stderr, "uac2_kpatch: invalid UAC2_KPATCH_OFFSET=%s\n", off_env);
        return 1;
    }

    if (!verify_kallsyms(kallsyms_path)) {
        return 1;
    }

    /* Cacheable PIPT mapping on Cortex-A7 keeps L1D/L2 coherent before icache flush. */
    open_flags = (mode == MODE_CHECK) ? O_RDONLY : O_RDWR;
    prot = (mode == MODE_CHECK) ? PROT_READ : (PROT_READ | PROT_WRITE);
    fd = open(mem_path, open_flags);
    if (fd < 0) {
        fprintf(stderr, "uac2_kpatch: cannot open %s: %s\n", mem_path, strerror(errno));
        return 1;
    }

    map = mmap(NULL, UAC2_PAGE_SIZE, prot, MAP_SHARED, fd, (off_t)phys_page);
    if (map == MAP_FAILED) {
        fprintf(stderr, "uac2_kpatch: mmap %s @ 0x%08lx failed: %s\n",
                mem_path, phys_page, strerror(errno));
        close(fd);
        return 1;
    }

    words = (volatile uint32_t *)map;
    for (i = 0; i < count; i++) {
        uint32_t cur = words[k_patches[i].offset / 4U];
        if (cur != k_patches[i].stock) {
            all_stock = 0;
        }
        if (cur != k_patches[i].patched) {
            all_patched = 0;
        }
    }

    if (mode == MODE_CHECK) {
        int rc = all_patched ? 0 : (all_stock ? 2 : 1);
        printf("uac2_kpatch: %s\n",
               all_patched ? "patched" : (all_stock ? "stock" : "mismatch"));
        munmap(map, UAC2_PAGE_SIZE);
        close(fd);
        return rc;
    }

    if (mode == MODE_APPLY) {
        if (all_patched) {
            printf("uac2_kpatch: already patched\n");
            munmap(map, UAC2_PAGE_SIZE);
            close(fd);
            return 0;
        }
        if (!all_stock) {
            for (i = 0; i < count; i++) {
                uint32_t cur = words[k_patches[i].offset / 4U];
                if (cur != k_patches[i].stock) {
                    fprintf(stderr, "uac2_kpatch: unexpected opcode 0x%08x at +0x%03x (expected 0x%08x)\n",
                            cur, k_patches[i].offset, k_patches[i].stock);
                }
            }
            munmap(map, UAC2_PAGE_SIZE);
            close(fd);
            return 1;
        }
        for (i = 0; i < count; i++) {
            words[k_patches[i].offset / 4U] = k_patches[i].patched;
        }
    } else {
        if (all_stock) {
            printf("uac2_kpatch: already stock\n");
            munmap(map, UAC2_PAGE_SIZE);
            close(fd);
            return 0;
        }
        if (!all_patched) {
            fprintf(stderr, "uac2_kpatch: cannot revert; opcodes do not match patched state\n");
            munmap(map, UAC2_PAGE_SIZE);
            close(fd);
            return 1;
        }
        for (i = 0; i < count; i++) {
            words[k_patches[i].offset / 4U] = k_patches[i].stock;
        }
    }

    msync(map, UAC2_PAGE_SIZE, MS_SYNC);
#if defined(__GNUC__) && defined(__arm__)
    __builtin___clear_cache((char *)map, (char *)map + UAC2_PAGE_SIZE);
#endif

    for (i = 0; i < count; i++) {
        uint32_t expected = (mode == MODE_APPLY) ? k_patches[i].patched : k_patches[i].stock;
        uint32_t actual = words[k_patches[i].offset / 4U];
        if (actual != expected) {
            fprintf(stderr, "uac2_kpatch: readback mismatch at +0x%03x (got 0x%08x, expected 0x%08x)\n",
                    k_patches[i].offset, actual, expected);
            munmap(map, UAC2_PAGE_SIZE);
            close(fd);
            return 1;
        }
    }

    printf("uac2_kpatch: %s %u/%u fixes\n",
           (mode == MODE_APPLY) ? "applied" : "reverted",
           (unsigned int)count, (unsigned int)count);
    munmap(map, UAC2_PAGE_SIZE);
    close(fd);
    return 0;
}
