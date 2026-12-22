/* Minimal assertions shared by the Linux-only gate programs. Each program is
 * plain C/Objective-C against public APIs; it prints one line per named case
 * and exits non-zero if any assertion in any case failed. */
#ifndef LINUX_GATE_CHECK_H
#define LINUX_GATE_CHECK_H
#include <math.h>
#include <stdio.h>
#include <string.h>

static int check_failures, check_case_failures, check_assertions;
#define CHECK(cond, ...) do { \
	check_assertions++; \
	if (!(cond)) { \
		check_failures++; check_case_failures++; \
		if (check_case_failures <= 8) { printf("  %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(" " __VA_ARGS__); puts(""); } \
	} \
} while (0)
#define CHECK_EQ(a, b) do { long long a_ = (long long)(a), b_ = (long long)(b); CHECK(a_ == b_, "%s: got %lld, want %lld", #a, a_, b_); } while (0)
#define CHECK_NEAR(a, b, tol) do { double a_ = (a), b_ = (b); CHECK(a_ == b_ || fabs(a_ - b_) <= (tol), "%s: got %.17g, want %.17g", #a, a_, b_); } while (0)
#define CASE(fn) do { check_case_failures = 0; int before_ = check_assertions; fn(); \
	if (check_assertions == before_) { check_failures++; check_case_failures++; } \
	printf("%s %s (%d assertions)\n", check_case_failures ? "FAIL" : "PASS", #fn, check_assertions - before_); fflush(stdout); } while (0)
#define CHECK_DONE() (printf("RESULT %s assertions=%d failures=%d\n", check_failures ? "FAIL" : "PASS", check_assertions, check_failures), check_failures != 0)
#endif
