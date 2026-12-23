#ifndef CHECK_H
#define CHECK_H
#include <math.h>
#include <stdio.h>
static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_NEAR(a, b, tol) do { const double a_ = (a), b_ = (b); g_checks++; \
    if (!(fabs(a_ - b_) <= (tol))) { g_fails++; \
    printf("  FAIL %s:%d: %s = %g, expected %g\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)
#define RUN(f) do { const int before = g_fails; f(); \
    printf("%s %s\n", g_fails == before ? "ok  " : "FAIL", #f); } while (0)
#define DONE() (printf("%d checks, %d failed\n", g_checks, g_fails), g_fails != 0)
#endif
