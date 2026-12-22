/* LINK: Foundation CoreFoundation objc cxx */
// The Objective-C runtime and mixed unwinding: objc/runtime.h, objc/message.h,
// the Itanium C++ ABI and the x86_64 calling convention.
#include "check_objc.h"
#include <objc/message.h>
#include <objc/runtime.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <pthread.h>
#include <stdexcept>
#include <string>
#include <immintrin.h>
extern "C" id objc_initWeak(id *, id); extern "C" void objc_destroyWeak(id *);

struct Two { long a, b; };
struct TwoD { double a, b; };
struct Mixed { double a; long b; };
struct Big { double v[5]; };
struct Small { char c[3]; };
typedef float F4 __attribute__((vector_size(16)));

@interface Base : NSObject { @public int ivar; }
@property (nonatomic, copy, readonly) NSString *title;
- (int)number; - (float)single:(float)x; - (double)real:(double)x; - (long double)extended:(long double)x;
- (Two)two:(long)x; - (TwoD)twoD:(double)x; - (Mixed)mixed:(double)x; - (Big)big:(double)x; - (Small)small;
- (F4)vector:(F4)x; - (_Complex double)complex:(double)x; - (bool)truth;
- (double)many:(int)a :(double)b :(long)c :(float)d :(char)e :(short)f :(id)g :(double)h :(int)i :(int)j :(double)k :(Big)l :(double)m :(double)n :(double)o :(double)p :(double)q;
- (int)sum:(int)count, ...;
+ (NSString *)kind;
@end
@implementation Base
- (int)number { return 42; } - (float)single:(float)x { return x * 2; } - (double)real:(double)x { return x * 2; } - (long double)extended:(long double)x { return x * 2; }
- (Two)two:(long)x { return {x, x + 1}; } - (TwoD)twoD:(double)x { return {x, x + 1}; } - (Mixed)mixed:(double)x { return {x, (long)x + 1}; }
- (Big)big:(double)x { return {{x, x + 1, x + 2, x + 3, x + 4}}; } - (Small)small { return {{'a', 'b', 'c'}}; }
- (F4)vector:(F4)x { return x + x; } - (_Complex double)complex:(double)x { return __builtin_complex(x, -x); } - (bool)truth { return true; }
- (double)many:(int)a :(double)b :(long)c :(float)d :(char)e :(short)f :(id)g :(double)h :(int)i :(int)j :(double)k :(Big)l :(double)m :(double)n :(double)o :(double)p :(double)q
{ return a + b * 10 + c * 100 + d + e + f + (g == self) + h + i + j + k + l.v[4] + m + n + o + p + q; }
- (int)sum:(int)count, ... { va_list l; va_start(l, count); int s = 0; while (count--) s += va_arg(l, int); va_end(l); return s; }
+ (NSString *)kind { return @"base"; }
@end
@interface Derived : Base @end
@implementation Derived
- (int)number { return [super number] + 1; } - (Big)big:(double)x { Big b = [super big:x]; b.v[0] = -1; return b; } - (double)real:(double)x { return [super real:x] + 1; }
+ (NSString *)kind { return [[super kind] stringByAppendingString:@"+"]; }
@end

static void dispatch()
{
	Base *b = [Base new], *d = [Derived new];
	EQ(b.number, 42); EQ(d.number, 43); NEAR([b single:1.5f], 3, 0); NEAR([d real:1.5], 4, 0);
	OK([b extended:1.25L] == 2.5L); EQ([b two:7].b, 8); NEAR([b twoD:7].b, 8, 0);
	OK([b mixed:7].a == 7 && [b mixed:7].b == 8); NEAR([b big:1].v[4], 5, 0); OK([d big:1].v[0] == -1 && [d big:1].v[4] == 5);
	OK([b small].c[2] == 'c'); F4 v = {1, 2, 3, 4}; v = [b vector:v]; NEAR(v[3], 8, 0);
	_Complex double z = [b complex:3]; OK(__real__ z == 3 && __imag__ z == -3); OK([b truth]);
	Big big = {{0, 0, 0, 0, 5}};
	NEAR([b many:1 :2 :3 :4 :5 :6 :b :8 :9 :10 :11 :big :12 :13 :14 :15 :16], 1 + 20 + 300 + 4 + 5 + 6 + 1 + 8 + 9 + 10 + 11 + 5 + 12 + 13 + 14 + 15 + 16, 0);
	EQ(([b sum:4, 1, 2, 3, 4]), 10);
	SAME([Derived kind], @"base+");
	Base *none = nil;
	EQ([none number], 0); NEAR([none real:1], 0, 0); OK([none extended:1] == 0); OK([none two:1].b == 0 && [none twoD:1].b == 0 && [none mixed:1].b == 0);
	Big zero = [none big:1]; NEAR(zero.v[4], 0, 0);
	EQ(((int (*)(id, SEL))objc_msgSend)(d, @selector(number)), 43);
	Big back; ((void (*)(Big *, id, SEL, double))objc_msgSend_stret)(&back, b, @selector(big:), 2.0); NEAR(back.v[1], 3, 0);
	OK(((long double (*)(id, SEL, long double))objc_msgSend_fpret)(b, @selector(extended:), 2.0L) == 4.0L);
	struct objc_super up = {d, [Base class]};
	EQ(((int (*)(struct objc_super *, SEL))objc_msgSendSuper)(&up, @selector(number)), 42);
	EQ(((int (*)(id, SEL))[b methodForSelector:@selector(number)])(b, @selector(number)), 42);
	THROWS(NSInvalidArgumentException, [(id)b performSelector:NSSelectorFromString(@"noSuchThing:") withObject:nil]);
}

// Every argument register must survive the first, slow lookup.
static id lateMethod(id self, SEL _cmd, double a, F4 v, long c) { return [NSString stringWithFormat:@"%s %g %g %ld", sel_getName(_cmd), a, v[2], c]; }
@interface Resolver : NSObject { @public NSMutableArray *log; id target; } @end
@implementation Resolver
+ (BOOL)resolveInstanceMethod:(SEL)s { if (s == sel_registerName("late:vector:count:")) { class_addMethod(self, s, (IMP)lateMethod, "@@:d{?=ffff}q"); return YES; } return [super resolveInstanceMethod:s]; }
+ (BOOL)resolveClassMethod:(SEL)s { if (s == sel_registerName("lateClass")) { class_addMethod(object_getClass(self), s, imp_implementationWithBlock(^(id me) { return 9; }), "i@:"); return YES; } return [super resolveClassMethod:s]; }
- (id)forwardingTargetForSelector:(SEL)s { return s == @selector(length) ? @"four" : nil; }
- (NSMethodSignature *)methodSignatureForSelector:(SEL)s { return [super methodSignatureForSelector:s] ?: [Base instanceMethodSignatureForSelector:s]; }
- (void)forwardInvocation:(NSInvocation *)i { log = log ?: [NSMutableArray new]; [log addObject:NSStringFromSelector(i.selector)]; [i invokeWithTarget:target]; }
@end

static void forwarding()
{
	Resolver *r = [Resolver new]; r->target = [Derived new];
	F4 v = {1, 2, 3, 4};
	SAME((((id (*)(id, SEL, double, F4, long))objc_msgSend)(r, sel_registerName("late:vector:count:"), 1.5, v, 77)), @"late:vector:count: 1.5 3 77");
	EQ(((int (*)(id, SEL))objc_msgSend)([Resolver class], sel_registerName("lateClass")), 9);
	EQ([(NSString *)r length], 4);
	EQ([(Base *)r number], 43); NEAR([(Base *)r real:2], 5, 0); NEAR([(Base *)r single:2], 4, 0);
	NEAR([(Base *)r big:3].v[4], 7, 0); EQ([(Base *)r two:3].b, 4); NEAR([(Base *)r twoD:3].b, 4, 0); EQ([(Base *)r mixed:3].b, 4);
	OK([(Base *)r extended:3] == 6);
	Big big = {{0, 0, 0, 0, 5}};
	NEAR([(Base *)r many:1 :2 :3 :4 :5 :6 :nil :8 :9 :10 :11 :big :12 :13 :14 :15 :16], 1 + 20 + 300 + 4 + 5 + 6 + 8 + 9 + 10 + 11 + 5 + 12 + 13 + 14 + 15 + 16, 0);
	OK([r->log containsObject:@"many:::::::::::::::::"]); EQ(r->log.count, 9);
	NSInvocation *i = [NSInvocation invocationWithMethodSignature:[Base instanceMethodSignatureForSelector:@selector(two:)]];
	long arg = 5; Two two; i.selector = @selector(two:); [i setArgument:&arg atIndex:2]; [i invokeWithTarget:[Base new]]; [i getReturnValue:&two];
	OK(two.a == 5 && two.b == 6); EQ(i.methodSignature.methodReturnLength, sizeof(Two)); EQ(i.methodSignature.numberOfArguments, 3);
	OK([Resolver instancesRespondToSelector:sel_registerName("late:vector:count:")]);
}

static int cleaned;
static void adder(id self, SEL _cmd) { cleaned++; }
static void classes()
{
	EQ((long)sel_registerName("number"), (long)@selector(number)); OK(sel_isEqual(NSSelectorFromString(@"a:b:"), sel_getUid("a:b:")));
	Class made = objc_allocateClassPair([Base class], "GateMade", 0);
	OK(made != Nil && objc_allocateClassPair([NSObject class], "Base", 0) == Nil);
	OK(class_addIvar(made, "extra", sizeof(double), 3, "d")); OK(class_addMethod(made, @selector(finish), (IMP)adder, "v@:")); OK(!class_addMethod(made, @selector(finish), (IMP)adder, "v@:"));
	OK(class_addMethod(made, @selector(number), imp_implementationWithBlock(^int(id me) { return 100 + ((Base *)me)->ivar; }), "i@:"));
	OK(class_addProtocol(made, @protocol(NSCopying))); objc_registerClassPair(made);
	OK(objc_getClass("GateMade") == made && NSClassFromString(@"GateMade") == made); OK(!class_addIvar(made, "late", 1, 0, "c"));
	Base *m = [made new]; m->ivar = 5; EQ(m.number, 105); OK([m isKindOfClass:[Base class]] && [m conformsToProtocol:@protocol(NSCopying)] && [m respondsToSelector:@selector(finish)]);
	Ivar extra = class_getInstanceVariable(made, "extra"); OK(extra && ivar_getOffset(extra) % 8 == 0 && ivar_getOffset(extra) >= (long)class_getInstanceSize([Base class]) - 7);
	EQ(class_getInstanceSize(made), ivar_getOffset(extra) + 8); [m release]; objc_disposeClassPair(made); OK(objc_getClass("GateMade") == Nil);

	Method n = class_getInstanceMethod([Base class], @selector(two:));
	EQ(method_getNumberOfArguments(n), 3); char *type = method_copyReturnType(n); OK(strcmp(type, "{Two=qq}") == 0); free(type);
	unsigned count; Method *all = class_copyMethodList([Derived class], &count); EQ(count, 3); free(all);
	objc_property_t p = class_getProperty([Base class], "title"); OK(p && strcmp(property_getAttributes(p), "T@\"NSString\",R,C,N,V_title") == 0);
	char *c = property_copyAttributeValue(p, "T"); OK(c && strcmp(c, "@\"NSString\"") == 0); free(c);
	Method one = class_getInstanceMethod([Base class], @selector(single:)), other = class_getInstanceMethod([Base class], @selector(truth)); (void)other;
	IMP before = method_setImplementation(one, imp_implementationWithBlock(^float(id me, float x) { return -x; })); NEAR([[Base new] single:3], -3, 0);
	OK(imp_removeBlock(method_setImplementation(one, before))); NEAR([[Base new] single:3], 6, 0);
	Base *b = [Base new]; Class old = object_setClass(b, [Derived class]); OK(old == [Base class]); EQ(b.number, 43); [b release];
	int total = objc_getClassList(NULL, 0); OK(total > 500); Class *list = objc_copyClassList(&count); OK((int)count >= total); free(list);
	OK(class_getSuperclass([Derived class]) == [Base class] && class_isMetaClass(object_getClass([Base class])) && object_getClass(object_getClass([Base class])) == object_getClass([NSObject class]));
}

static int unwound;
struct Guard { ~Guard() { unwound++; } };
static void thrower(int kind)
{
	Guard g;
	if (kind == 0) @throw [NSException exceptionWithName:@"Gate" reason:@"r" userInfo:@{@"k": @1}];
	if (kind == 1) throw std::runtime_error("cxx");
	if (kind == 2) throw 7;
	if (kind == 3) @throw @"string";
}
static void exceptions()
{
	int final = 0; unwound = 0;
	@try { @try { Guard g; thrower(0); } @finally { final++; } } @catch (NSString *s) { OK(false); } @catch (NSException *e) { SAME(e.userInfo[@"k"], @1); OK(e.callStackReturnAddresses.count > 1); }
	EQ(final, 1); EQ(unwound, 2);
	try { Guard g; @try { thrower(1); } @catch (id any) { OK(false); } @finally { final++; } } catch (std::exception &e) { OK(strcmp(e.what(), "cxx") == 0); }
	EQ(final, 2); EQ(unwound, 4);
	@try { thrower(1); } @catch (...) { final++; } EQ(final, 3);
	try { thrower(0); } catch (NSException *e) { SAME(e.name, @"Gate"); final++; } EQ(final, 4);
	try { thrower(0); } catch (NSString *) { OK(false); } catch (id e) { OK([e isKindOfClass:[NSException class]]); final++; } EQ(final, 5);
	try { thrower(3); } catch (...) { try { throw; } catch (NSString *s) { SAME(s, @"string"); final++; } } EQ(final, 6);
	@try { @try { thrower(0); } @catch (NSException *e) { @throw; } } @catch (NSException *e) { SAME(e.name, @"Gate"); final++; } EQ(final, 7);
	// through frames of Foundation, dispatch and CoreFoundation
	unwound = 0;
	@try { [@[@1, @2] enumerateObjectsUsingBlock:^(id o, NSUInteger i, BOOL *stop) { thrower(0); }]; } @catch (NSException *e) { final++; } EQ(final, 8);
	try { [@[@2, @1] sortedArrayUsingComparator:^NSComparisonResult(id a, id b) { thrower(1); return NSOrderedSame; }]; } catch (std::runtime_error &) { final++; } EQ(final, 9);
	@try { [@[@1] makeObjectsPerformSelector:NSSelectorFromString(@"nope")]; } @catch (NSException *e) { SAME(e.name, NSInvalidArgumentException); final++; } EQ(final, 10);
	EQ(unwound, 2);
	@synchronized (@"lock") { final++; }
	NSObject *lock = [NSObject new];
	@try { @synchronized (lock) { thrower(0); } } @catch (id e) {}
	dispatch_semaphore_t done = dispatch_semaphore_create(0); __block int got = 0;
	dispatch_async(dispatch_get_global_queue(0, 0), ^{ @synchronized (lock) { got = 1; } dispatch_semaphore_signal(done); });
	OK(dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0 && got == 1);
	for (int i = 0; i < 20000; i++) @autoreleasepool { @try { thrower(i & 1 ? 0 : 3); } @catch (id e) {} }
	EQ(unwound, 20003);
}

@interface Counted : NSObject @end
static int live;
@implementation Counted - (id)init { __sync_fetch_and_add(&live, 1); return self; } - (void)dealloc { __sync_fetch_and_sub(&live, 1); [super dealloc]; } @end
static void ownership()
{
	live = 0;
	@autoreleasepool { [[Counted new] autorelease]; @autoreleasepool { [[Counted new] autorelease]; EQ(live, 2); } EQ(live, 1); } EQ(live, 0);
	NSThread *t = [[NSThread alloc] initWithBlock:^{ [[Counted new] autorelease]; }]; [t start]; while (!t.finished) usleep(1000);
	for (int i = 0; i < 1000 && live; i++) usleep(1000); EQ(live, 0);
	pthread_t raw; pthread_create(&raw, NULL, [](void *) -> void * { @autoreleasepool { [[Counted new] autorelease]; } return NULL; }, NULL); pthread_join(raw, NULL); EQ(live, 0);
	Counted *c = [Counted new]; for (int i = 0; i < 300; i++) [c retain]; EQ(c.retainCount, 301); for (int i = 0; i < 300; i++) [c release]; EQ(live, 1);
	static char key, weakKey; NSObject *host = [NSObject new]; objc_setAssociatedObject(host, &key, c, OBJC_ASSOCIATION_RETAIN); [c release]; EQ(live, 1); @autoreleasepool { OK(objc_getAssociatedObject(host, &key) == c && objc_getAssociatedObject(host, &weakKey) == nil); }
	NSMutableString *s = [NSMutableString stringWithString:@"a"]; objc_setAssociatedObject(host, &weakKey, s, OBJC_ASSOCIATION_COPY_NONATOMIC); [s appendString:@"b"]; SAME(objc_getAssociatedObject(host, &weakKey), @"a");
	[host release]; EQ(live, 0);
	id weak = nil; c = [Counted new]; objc_initWeak(&weak, c); @autoreleasepool { OK(objc_loadWeak(&weak) == c); } [c release];
	@autoreleasepool { OK(objc_loadWeak(&weak) == nil); } objc_destroyWeak(&weak);
	c = [Counted new]; dispatch_apply(64, dispatch_get_global_queue(0, 0), ^(size_t i) { for (int k = 0; k < 2000; k++) { [c retain]; [c release]; } }); EQ(c.retainCount, 1); [c release];
	OK([@5 retainCount] > 0); SAME([[@5 retain] autorelease], @5);
	EQ(live, 1 - 1);
}

static void categoriesBefore() {}
@interface Base (Extra) - (int)extra; @end
@implementation Base (Extra) - (int)extra { return ivar * 2; } + (void)load { categoriesBefore(); cleaned += 1000; } @end
__attribute__((noinline)) static void loading()
{
	OK(cleaned >= 1000); Base *b = [Base new]; b->ivar = 4; EQ(b.extra, 8);
	void *frames[32]; int n = backtrace(frames, 32); OK(n > 2);
	OK(dladdr != NULL); Dl_info info; OK(dladdr((void *)[Base instanceMethodForSelector:@selector(extra)], &info) && info.dli_sname && strstr(info.dli_sname, "Base(Extra) extra"));
	char **names = backtrace_symbols(frames, n); OK(names && strstr(names[0], "loading")); free(names);
}

int main()
{
	OBJC_CASE(dispatch); OBJC_CASE(forwarding); OBJC_CASE(classes); OBJC_CASE(exceptions); OBJC_CASE(ownership); OBJC_CASE(loading);
	return CHECK_DONE();
}
