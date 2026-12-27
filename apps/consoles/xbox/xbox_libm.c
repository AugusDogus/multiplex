/*
 * C library functions FFmpeg calls that nxdk leaves as assert(0). The linker
 * takes these before nxdk's.
 */
#include <math.h>

long lrint(double x) {
  long out;
  __asm__ volatile("fistpl %0" : "=m"(out) : "t"(x) : "st");
  return out;
}

long long llrint(double x) {
  long long out;
  __asm__ volatile("fistpll %0" : "=m"(out) : "t"(x) : "st");
  return out;
}

long lrintf(float x) { return lrint(x); }
long long llrintf(float x) { return llrint(x); }

double scalbn(double x, int n) {
  double out;
  __asm__ volatile("fscale" : "=t"(out) : "0"(x), "u"((double)n));
  return out;
}

double exp2(double x) { return pow(2.0, x); }

float log2f(float x) {
  double out;
  __asm__ volatile("fyl2x" : "=t"(out) : "0"((double)x), "u"(1.0) : "st(1)");
  return (float)out;
}

double cbrt(double x) {
  return x < 0.0 ? -pow(-x, 1.0 / 3.0) : x > 0.0 ? pow(x, 1.0 / 3.0) : x;
}

float cbrtf(float x) { return (float)cbrt(x); }
