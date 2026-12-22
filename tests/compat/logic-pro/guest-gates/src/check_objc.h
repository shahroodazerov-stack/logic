/* Assertions whose arguments may contain Objective-C literals and message sends
 * (the preprocessor would split those at every comma in a plain macro). */
#ifndef LINUX_GATE_CHECK_OBJC_H
#define LINUX_GATE_CHECK_OBJC_H
#import <Foundation/Foundation.h>
#include "check.h"

static void ok_at(int line, const char *text, bool good) { CHECK(good, "line %d: %.200s", line, text); }
static void eq_at(int line, const char *text, long long got, long long want) { CHECK(got == want, "line %d: %.200s: got %lld, want %lld", line, text, got, want); }
static void near_at(int line, const char *text, double got, double want, double tolerance) { CHECK(got == want || fabs(got - want) <= tolerance, "line %d: %.200s: got %.17g, want %.17g", line, text, got, want); }
static void same_at(int line, const char *text, id got, id want) { CHECK(got == want || [got isEqual:want], "line %d: %.200s: got %.300s, want %.300s", line, text, [[got description] UTF8String] ?: "nil", [[want description] UTF8String] ?: "nil"); }
#define OK(...) ok_at(__LINE__, #__VA_ARGS__, (__VA_ARGS__))
#define EQ(...) eq_at(__LINE__, #__VA_ARGS__, __VA_ARGS__)
#define NEAR(...) near_at(__LINE__, #__VA_ARGS__, __VA_ARGS__)
#define SAME(...) same_at(__LINE__, #__VA_ARGS__, __VA_ARGS__)
#define THROWS(exception, ...) do { NSString *name_ = nil; \
	@try { __VA_ARGS__; } @catch (NSException *e_) { name_ = [e_ name]; } \
	CHECK([name_ isEqualToString:exception], "line %d: %.200s: threw %s", __LINE__, #__VA_ARGS__, [name_ UTF8String] ?: "nothing"); } while (0)
/* An exception outside THROWS fails its case and lets the others run. */
#define OBJC_CASE(fn) do { check_case_failures = 0; int before_ = check_assertions; \
	@autoreleasepool { @try { fn(); } @catch (NSException *e_) { CHECK(false, "%s raised %s: %s", #fn, [[e_ name] UTF8String], [[e_ reason] UTF8String]); } } \
	printf("%s %s (%d assertions)\n", check_case_failures ? "FAIL" : "PASS", #fn, check_assertions - before_); fflush(stdout); } while (0)
#endif
