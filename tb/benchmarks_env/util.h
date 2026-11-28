#ifndef __UTIL_H
#define __UTIL_H

#include <stddef.h>
#include <stdint.h>

extern volatile uint32_t _stats_addr;

static inline void setStats(int enable) {
    __asm__ volatile ("" ::: "memory");
    _stats_addr = (uint32_t)enable;
    __asm__ volatile ("" ::: "memory");
}

static int verify(int n, const volatile int* test, const int* verify_arr) {
    int i;
    for (i = 0; i < (n / 2) * 2; i += 2) {
        int t0 = test[i], t1 = test[i + 1];
        int v0 = verify_arr[i], v1 = verify_arr[i + 1];
        if (t0 != v0) return i + 1;
        if (t1 != v1) return i + 2;
    }
    if ((n % 2) != 0 && test[n - 1] != verify_arr[n - 1])
        return n;
    return 0;
}

#endif
