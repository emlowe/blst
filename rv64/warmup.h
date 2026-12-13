/* Spin until the cpufreq governor has brought this core to full speed. */
#ifndef RV64_WARMUP_H
#define RV64_WARMUP_H
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <time.h>

static double now_ns(void)
{   struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e9 + ts.tv_nsec;   }

static long read_freq(const char *what)
{
    char path[128]; long v = 0; FILE *f; int cpu = 0;
#ifdef __linux__
    cpu = sched_getcpu();
#endif
    snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/%s", cpu, what);
    if ((f = fopen(path, "r")) != NULL) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}

static void wait_full_speed(void)
{
    long max = read_freq("cpuinfo_max_freq");
    double t0 = now_ns();
    volatile unsigned long x = 1;
    int ok = 0;
    while (now_ns() - t0 < 30e9) {
        double t1 = now_ns();
        while (now_ns() - t1 < 1e8) x = x * 6364136223846793005ul + 1;
        if (max == 0) { if (now_ns() - t0 > 3e9) break; continue; }
        ok = read_freq("scaling_cur_freq") >= max ? ok + 1 : 0;
        if (ok >= 3) break;
    }
}
#endif
