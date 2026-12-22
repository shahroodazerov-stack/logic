/* LINK: Foundation CoreFoundation objc cxx */
/* FLAGS: -fobjc-arc -fobjc-exceptions */
// Automatic reference counting and blocks: what lives how long, across
// frameworks, threads and exceptions.
#include "check_objc.h"
#include <Block.h>
#include <atomic>
#include <functional>
#include <string>
#include <objc/runtime.h>
#include <vector>

static std::atomic<int> live;
@interface Node : NSObject { @public int tag; }
@property (strong) Node *child; @property (weak) Node *parent; @property (copy) int (^work)(int);
+ (instancetype)tagged:(int)t;
@end
@implementation Node
+ (instancetype)tagged:(int)t { Node *n = [Node new]; n->tag = t; return n; }
- (id)init { if ((self = [super init])) live++; return self; } - (void)dealloc { live--; }
@end
struct Holder { Node *n; int *copies; Holder(Node *x, int *c) : n(x), copies(c) {} Holder(const Holder &o) : n(o.n), copies(o.copies) { ++*copies; } ~Holder() {} };

static void cycles()
{
	@autoreleasepool { Node *a = [Node tagged:1]; a.child = [Node tagged:2]; a.child.parent = a; EQ(live, 2); OK(a.child.parent == a); } EQ(live, 0);
	__weak Node *w; @autoreleasepool { Node *a = [Node tagged:3]; w = a; OK(w == a); } OK(w == nil); EQ(live, 0);
	@autoreleasepool { NSMutableArray *all = [NSMutableArray array]; for (int i = 0; i < 100; i++) { [all addObject:[Node tagged:i]]; if (i) ((Node *)all[i]).parent = all[i - 1]; } [all removeObjectAtIndex:0]; OK(((Node *)all[0]).parent == nil); } EQ(live, 0);
	@autoreleasepool { std::vector<Node *> v; for (int i = 0; i < 10; i++) v.push_back([Node new]); v.erase(v.begin(), v.begin() + 5); EQ(live, 5); std::vector<Node *> o(v); v.clear(); EQ(live, 5); } EQ(live, 0);
	NSMapTable *table = [NSMapTable strongToWeakObjectsMapTable]; Node *kept = [Node tagged:1]; @autoreleasepool { [table setObject:kept forKey:@"k"]; [table setObject:[Node new] forKey:@"g"]; } @autoreleasepool { OK([table objectForKey:@"k"] == kept && [table objectForKey:@"g"] == nil); } kept = nil;
	NSHashTable *set = [NSHashTable weakObjectsHashTable]; @autoreleasepool { Node *n = [Node new]; [set addObject:n]; OK([set containsObject:n]); } EQ(set.allObjects.count, 0); EQ(live, 0);
}

static int (^counter(int start))(void) { __block int n = start; return ^{ return n++; }; }
static void captures()
{
	int (^a)(void) = counter(5), (^b)(void) = counter(50); a(); a(); EQ(a(), 7); EQ(b(), 50);
	__block int shared = 1; void (^inc)(void) = ^{ shared++; }; inc(); void (^more)(void) = [inc copy]; more(); shared += 10; more(); EQ(shared, 14);
	@autoreleasepool { Node *n = [Node tagged:4]; int (^outer)(int) = ^(int x) { int (^inner)(int) = ^(int y) { return n->tag * x + y; }; return inner(1); }; n = nil; EQ(outer(3), 13); EQ(live, 1); } EQ(live, 0);
	@autoreleasepool { Node *n = [Node tagged:6]; __weak Node *w = n; n.work = ^(int x) { Node *s = w; return s ? s->tag + x : -1; }; int (^out)(int) = n.work; EQ(out(1), 7); n = nil; } EQ(live, 0);
	int copies = 0; @autoreleasepool { Holder h([Node new], &copies); void (^c)(void) = [^{ (void)h.n; } copy]; int first = copies; void (^again)(void) = [c copy]; EQ(copies, first); OK(copies >= 1 && c == again); } EQ(live, 0);
	void (^global)(void) = ^{}; OK([global copy] == global && [global isKindOfClass:NSClassFromString(@"NSBlock")]);
	struct Plain { int v[8]; } p = {{1, 2, 3, 4, 5, 6, 7, 8}}; Plain (^big)(int) = ^(int k) { Plain q = p; q.v[7] += k; return q; }; EQ(big(2).v[7], 10);
	double (^mix)(double, long, float, id) = ^(double x, long y, float z, id o) { return x + y + z + [o intValue]; }; NEAR(mix(1.5, 2, .25f, @3), 6.75, 0);
	NSString *name = @"x"; void (^set)(void); __block NSString *result; set = ^{ result = [name stringByAppendingString:@"y"]; }; set(); SAME(result, @"xy");
	std::function<int(int)> f = [=](int x) { return (int)name.length + x; }; int (^wrapped)(int) = ^(int x) { return f(x); }; EQ(wrapped(4), 5);
	NSArray *all = @[^{ return 1; }, ^{ return 2; }]; int (^second)(void) = all[1]; EQ(second(), 2);
}

static void threads()
{
	std::atomic<int> *ran = new std::atomic<int>(0); dispatch_group_t g = dispatch_group_create(); dispatch_queue_t q = dispatch_queue_create("gate", DISPATCH_QUEUE_CONCURRENT);
	@autoreleasepool { for (int i = 0; i < 500; i++) { Node *n = [Node tagged:i]; __weak Node *w = n; dispatch_group_async(g, q, ^{ if (n->tag == i && w == n) ++*ran; }); } } dispatch_group_wait(g, DISPATCH_TIME_FOREVER); EQ(*ran, 500);
	dispatch_barrier_sync(q, ^{}); for (int i = 0; i < 1000 && live; i++) usleep(1000); EQ(live, 0);
	// a weak reference read while the object goes away is the object or nothing
	__block std::atomic<int> *bad = new std::atomic<int>(0);
	for (int round = 0; round < 200; round++) @autoreleasepool { __block Node *n = [Node tagged:77]; __weak Node *w = n; dispatch_group_async(g, q, ^{ for (int i = 0; i < 200; i++) { Node *s = w; if (s && s->tag != 77) ++*bad; } }); n = nil; dispatch_group_wait(g, DISPATCH_TIME_FOREVER); } EQ(*bad, 0); dispatch_barrier_sync(q, ^{});
	for (int i = 0; i < 1000 && live; i++) usleep(1000); EQ(live, 0);
	NSOperationQueue *ops = [NSOperationQueue new]; ran->store(0); NSBlockOperation *never = [NSBlockOperation blockOperationWithBlock:^{ ++*ran; }]; [never cancel]; [ops addOperation:never]; NSBlockOperation *first = [NSBlockOperation blockOperationWithBlock:^{ usleep(20000); ran->store(5); }], *then = [NSBlockOperation blockOperationWithBlock:^{ ran->store(*ran * 2); }]; [then addDependency:first]; [ops addOperation:then]; [ops addOperation:first]; [ops waitUntilAllOperationsAreFinished]; EQ(*ran, 10); OK(never.finished && never.cancelled);
	dispatch_block_t item = dispatch_block_create((dispatch_block_flags_t)0, ^{ ran->store(99); }); dispatch_block_cancel(item); dispatch_async(q, item); dispatch_barrier_sync(q, ^{}); EQ(*ran, 10); OK(dispatch_block_testcancel(item) != 0);
	id token; __block int notes = 0; @autoreleasepool { Node *n = [Node new]; token = [NSNotificationCenter.defaultCenter addObserverForName:@"gate" object:nil queue:nil usingBlock:^(NSNotification *x) { notes += n ? 1 : 0; }]; } [NSNotificationCenter.defaultCenter postNotificationName:@"gate" object:nil]; EQ(notes, 1); EQ(live, 1); @autoreleasepool { [NSNotificationCenter.defaultCenter removeObserver:token]; token = nil; } EQ(live, 0);
}

static void unwinding()
{
	int caught = 0;
	for (int i = 0; i < 50; i++) @autoreleasepool { try { Node *n = [Node tagged:i]; Holder h(n, &caught); std::vector<Node *> v(3, n); [@[n] enumerateObjectsUsingBlock:^(id o, NSUInteger k, BOOL *s) { Node *in = [Node new]; (void)in; throw std::string("x"); }]; } catch (std::string &) { caught++; } } EQ(caught, 50); OK(live <= 100);
	@autoreleasepool { __block Node *n = [Node new]; @try { [@{@"a": n} enumerateKeysAndObjectsUsingBlock:^(id k, id o, BOOL *s) { [NSException raise:@"E" format:@"%d", 3]; }]; } @catch (NSException *e) { SAME(e.reason, @"3"); } @finally { n = nil; } OK(n == nil); }
}

int main() { OBJC_CASE(cycles); OBJC_CASE(captures); OBJC_CASE(threads); OBJC_CASE(unwinding); return CHECK_DONE(); }
