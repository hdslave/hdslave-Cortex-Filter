// A program of known cost for checking the counter: between two marks it runs a loop of N iterations.
#include <stdio.h>
#include <stdlib.h>
__attribute__ ((noinline)) void audit_mark (void) { __asm__ volatile (""); }
volatile unsigned sink;
__attribute__ ((noinline)) void spin (unsigned n) { for (unsigned i = 0; i < n; ++i) sink += i; }
int main (int argc, char** argv)
{
    const unsigned n = argc > 1 ? (unsigned) atoi (argv[1]) : 1000;
    audit_mark();
    spin (n);
    audit_mark();
    spin (2 * n);
    audit_mark();
    return 0;
}
