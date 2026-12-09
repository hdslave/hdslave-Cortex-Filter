// probe.c on code of known cost, each part between the marks: a loop of two instructions a turn; COUNT lines read once;
// five lines that share one set of a four-way cache read in turn (each read a miss); four such lines (none after the
// first round). The fixed cost around each part cancels between two sizes, so run.sh compares differences. The lines
// read once are not the ones read in turn: a line already in the cache would be one miss fewer.
#include <stdlib.h>

__attribute__ ((noinline)) void bench_begin (void) { __asm__ volatile (""); }
__attribute__ ((noinline)) void bench_end (void) { __asm__ volatile (""); }

static __attribute__ ((noinline)) void spin (unsigned n) { __asm__ volatile ("1: subs %0, %0, #1\n bne 1b" : "+r" (n) : : "cc"); }
static __attribute__ ((noinline)) unsigned touch (const volatile unsigned char* p, unsigned count, unsigned stride, unsigned rounds)
{
    unsigned sum = 0;
    for (unsigned r = 0; r < rounds; ++r)
        for (unsigned i = 0; i < count; ++i)
            sum += p[i * stride];
    return sum;
}
static unsigned char pool[8 * 8192] __attribute__ ((aligned (8192))), once[512 * 32] __attribute__ ((aligned (32)));

int main (int argc, char** argv)
{
    const unsigned n = argc > 1 ? (unsigned) atoi (argv[1]) : 1000;
    unsigned sum = 0;
    bench_begin(), spin (n), bench_end();
    bench_begin(), sum += touch (once, n, 32, 1), bench_end();
    bench_begin(), sum += touch (pool, 5, 8192, n), bench_end();
    bench_begin(), sum += touch (pool, 4, 8192, n), bench_end();
    return sum != 0;
}
