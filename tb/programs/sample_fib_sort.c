#include <stdint.h>

// Writes Fibonacci sequence, bubble-sorted array, and CRC-like checksum
// into DMEM so Difftest checks both commit stream and final memory image.
static volatile uint32_t *const OUT_BUF = (volatile uint32_t *)0x0100;

static uint32_t fib(uint32_t n) {
    if (n <= 1) return n;
    uint32_t a = 0, b = 1;
    for (uint32_t i = 2; i <= n; i++) {
        uint32_t t = a + b;
        a = b;
        b = t;
    }
    return b;
}

static uint32_t fib_rec(uint32_t n) {
    if (n <= 1) return n;
    return fib_rec(n - 1) + fib_rec(n - 2);
}

static void bubble_sort(int32_t *arr, int n) {
    for (int i = 0; i < n - 1; i++) {
        for (int j = 0; j < n - 1 - i; j++) {
            if (arr[j] > arr[j + 1]) {
                int32_t tmp = arr[j];
                arr[j]      = arr[j + 1];
                arr[j + 1]  = tmp;
            }
        }
    }
}

int main(void) {
    // 1. Iterative vs recursive Fibonacci (stresses JAL/JALR/stack/branches)
    uint32_t f10_iter = fib(10);
    uint32_t f10_rec  = fib_rec(10);
    OUT_BUF[0] = f10_iter;
    OUT_BUF[1] = f10_rec;

    // 2. Bubble sort with negative + positive signed values (BLT/BGE/LW/SW)
    int32_t data[8] = {42, -7, 100, 0, -128, 19, 19, 3};
    bubble_sort(data, 8);
    for (int i = 0; i < 8; i++) {
        OUT_BUF[2 + i] = (uint32_t)data[i];
    }

    // 3. Byte and halfword stores/loads (SB/SH/LB/LBU/LH/LHU)
    volatile uint8_t  *bptr = (volatile uint8_t  *)0x0180;
    volatile int16_t  *hptr = (volatile int16_t  *)0x0190;
    bptr[0] = 0xAA;
    bptr[1] = 0x55;
    bptr[2] = 0xF0;
    bptr[3] = 0x0F;
    hptr[0] = -1234;
    hptr[1] = 5678;

    uint32_t acc = 0;
    acc += (uint32_t)(int32_t)(int8_t)bptr[0];
    acc += (uint32_t)bptr[1];
    acc += (uint32_t)(int32_t)hptr[0];
    acc += (uint32_t)(uint16_t)hptr[1];
    for (int i = 0; i < 10; i++) {
        acc = (acc << 3) ^ (acc >> 5) ^ OUT_BUF[i];
    }
    OUT_BUF[10] = acc;

    return (int)(acc ^ (f10_iter - f10_rec));
}
