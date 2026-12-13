/* Instructions and cycles per call, via perf_event_open (no perf tool needed).
 * Link with rv64-asm.S and ref.o (C reference under ref_* names). */
#define _GNU_SOURCE
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "warmup.h"

typedef uint64_t limb_t;
void mul_mont_384(limb_t *, const limb_t *, const limb_t *, const limb_t *, limb_t);
void ref_mul_mont_384(limb_t *, const limb_t *, const limb_t *, const limb_t *, limb_t);
void sqr_mont_384(limb_t *, const limb_t *, const limb_t *, limb_t);
void add_mod_384(limb_t *, const limb_t *, const limb_t *, const limb_t *);
void ref_add_mod_384(limb_t *, const limb_t *, const limb_t *, const limb_t *);
void sub_mod_384(limb_t *, const limb_t *, const limb_t *, const limb_t *);
void ref_sub_mod_384(limb_t *, const limb_t *, const limb_t *, const limb_t *);

static const limb_t P[6] = {
    0xb9feffffffffaaabull, 0x1eabfffeb153ffffull, 0x6730d2a0f6b0f624ull,
    0x64774b84f38512bfull, 0x4b1ba7b6434bacd7ull, 0x1a0111ea397fe69aull };
#define P0 0x89f3fffcfffcfffdull

static int ctr(uint64_t config)
{
    struct perf_event_attr a;
    memset(&a, 0, sizeof(a));
    a.type = PERF_TYPE_HARDWARE; a.size = sizeof(a); a.config = config;
    a.disabled = 1;     /* the SBI PMU's fixed counters cannot filter by privilege mode */
    return (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
}
static int fi, fc;
static void start(void) { ioctl(fi, PERF_EVENT_IOC_RESET, 0); ioctl(fc, PERF_EVENT_IOC_RESET, 0);
                          ioctl(fi, PERF_EVENT_IOC_ENABLE, 0); ioctl(fc, PERF_EVENT_IOC_ENABLE, 0); }
static void stop(const char *name, int n)
{
    uint64_t i = 0, c = 0;
    ioctl(fi, PERF_EVENT_IOC_DISABLE, 0); ioctl(fc, PERF_EVENT_IOC_DISABLE, 0);
    if (read(fi, &i, 8) != 8 || read(fc, &c, 8) != 8) { printf("read failed\n"); return; }
    printf("%-22s %7.1f insns  %7.1f cycles  %.2f insns/cycle\n", name, (double)i / n, (double)c / n, (double)i / c);
}
#define N 200000
#define RUN(name, stmt) do { int k; for (k = 0; k < 1000; k++) { stmt; } start(); for (k = 0; k < N; k++) { stmt; } stop(name, N); } while (0)

int main(void)
{
    limb_t a[6] = {1,2,3,4,5,6}, b[6] = {7,8,9,10,11,0x1234};
    fi = ctr(PERF_COUNT_HW_INSTRUCTIONS); fc = ctr(PERF_COUNT_HW_CPU_CYCLES);
    if (fi < 0 || fc < 0) { perror("perf_event_open"); return 1; }
    wait_full_speed();
    RUN("mul_mont_384  " LABEL_C, ref_mul_mont_384(a, a, b, P, P0));
    RUN("mul_mont_384  asm", mul_mont_384(a, a, b, P, P0));
    RUN("sqr_mont_384  asm", sqr_mont_384(a, a, P, P0));
    RUN("add_mod_384   " LABEL_C, ref_add_mod_384(a, a, b, P));
    RUN("add_mod_384   asm", add_mod_384(a, a, b, P));
    RUN("sub_mod_384   " LABEL_C, ref_sub_mod_384(a, a, b, P));
    RUN("sub_mod_384   asm", sub_mod_384(a, a, b, P));
    return 0;
}
