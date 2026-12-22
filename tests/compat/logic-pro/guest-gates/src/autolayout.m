/* LINK: AppKit Foundation */
/* Constraint based layout: the arithmetic of the documented constraint
 * equation, priorities, the visual format language, anchors, guides, stack
 * and grid views, windows that follow their content. */
#import <AppKit/AppKit.h>
#include "check_objc.h"

@interface Box : NSView { @public NSSize content; BOOL flipped; int layouts, updates; NSEdgeInsets insets; CGFloat baseline; } @end
@implementation Box
- (NSSize)intrinsicContentSize { return content; }
- (BOOL)isFlipped { return flipped; }
- (NSEdgeInsets)alignmentRectInsets { return insets; }
- (CGFloat)baselineOffsetFromBottom { return baseline; }
- (void)layout { [super layout]; layouts++; }
- (void)updateConstraints { updates++; [super updateConstraints]; }
@end

static Box *box(CGFloat w, CGFloat h) {
	Box *b = [[[Box alloc] initWithFrame:NSZeroRect] autorelease];
	b->content = NSMakeSize(w, h);
	b.translatesAutoresizingMaskIntoConstraints = NO;
	return b;
}
static Box *root(CGFloat w, CGFloat h) {
	Box *b = [[[Box alloc] initWithFrame:NSMakeRect(0, 0, w, h)] autorelease];
	b->content = NSMakeSize(-1, -1);
	b->flipped = YES;
	return b;
}
static void frame_at(int line, NSView *v, CGFloat x, CGFloat y, CGFloat w, CGFloat h) {
	NSRect f = v.frame;
	CHECK(fabs(f.origin.x - x) < 0.01 && fabs(f.origin.y - y) < 0.01 && fabs(f.size.width - w) < 0.01 && fabs(f.size.height - h) < 0.01,
	      "line %d: frame %s, want {{%g, %g}, {%g, %g}}", line, NSStringFromRect(f).UTF8String, x, y, w, h);
}
#define FRAME(...) frame_at(__LINE__, __VA_ARGS__)
#define NONE NSViewNoIntrinsicMetric

static void constants(void) {
	EQ(NSViewNoIntrinsicMetric, -1);
	EQ(NSLayoutPriorityRequired, 1000); EQ(NSLayoutPriorityDefaultHigh, 750); EQ(NSLayoutPriorityDefaultLow, 250);
	NSView *v = [[[NSView alloc] initWithFrame:NSMakeRect(0, 0, 10, 10)] autorelease];
	OK(v.translatesAutoresizingMaskIntoConstraints);
	OK(NSEqualSizes(v.intrinsicContentSize, NSMakeSize(NONE, NONE)));
	EQ([v contentHuggingPriorityForOrientation:NSLayoutConstraintOrientationHorizontal], 250);
	EQ([v contentCompressionResistancePriorityForOrientation:NSLayoutConstraintOrientationVertical], 750);
	EQ(v.constraints.count, 0); EQ(v.layoutGuides.count, 0);
	OK(![NSView requiresConstraintBasedLayout]);
}

static void equation(void) {
	Box *r = root(400, 300), *a = box(NONE, NONE);
	[r addSubview:a];
	NSLayoutConstraint *left = [NSLayoutConstraint constraintWithItem:a attribute:NSLayoutAttributeLeft relatedBy:NSLayoutRelationEqual toItem:r attribute:NSLayoutAttributeLeft multiplier:1 constant:10];
	NSLayoutConstraint *width = [NSLayoutConstraint constraintWithItem:a attribute:NSLayoutAttributeWidth relatedBy:NSLayoutRelationEqual toItem:r attribute:NSLayoutAttributeWidth multiplier:0.5 constant:-20];
	NSLayoutConstraint *top = [NSLayoutConstraint constraintWithItem:a attribute:NSLayoutAttributeTop relatedBy:NSLayoutRelationEqual toItem:r attribute:NSLayoutAttributeBottom multiplier:0.25 constant:0];
	NSLayoutConstraint *height = [NSLayoutConstraint constraintWithItem:a attribute:NSLayoutAttributeHeight relatedBy:NSLayoutRelationEqual toItem:nil attribute:NSLayoutAttributeNotAnAttribute multiplier:0 constant:50];
	OK(left.priority == 1000 && left.multiplier == 1 && left.constant == 10 && left.firstItem == a && left.secondItem == r);
	OK(!left.active);
	[r addConstraints:@[ left, width, top, height ]];
	OK(left.active); EQ(r.constraints.count, 4);
	[r layoutSubtreeIfNeeded];
	FRAME(a, 10, 75, 180, 50);
	left.constant = 30; height.constant = 60;
	[r layoutSubtreeIfNeeded];
	FRAME(a, 30, 75, 180, 60);
	[r setFrameSize:NSMakeSize(200, 100)];
	[r layoutSubtreeIfNeeded];
	FRAME(a, 30, 25, 80, 60);
	EQ(r->updates, 1);
	r->layouts = 0; [r layoutSubtreeIfNeeded]; EQ(r->layouts, 0);
	r.needsLayout = YES; [r layoutSubtreeIfNeeded]; EQ(r->layouts, 1); OK(!r.needsLayout);
	r.needsUpdateConstraints = YES; [r updateConstraintsForSubtreeIfNeeded]; EQ(r->updates, 2); OK(!r.needsUpdateConstraints);
	OK(![a hasAmbiguousLayout]);
	left.active = NO; EQ(r.constraints.count, 3);
	OK([a hasAmbiguousLayout]);
	EQ([a constraintsAffectingLayoutForOrientation:NSLayoutConstraintOrientationVertical].count, 2);
	EQ([a constraintsAffectingLayoutForOrientation:NSLayoutConstraintOrientationHorizontal].count, 1);
	/* leaving the hierarchy takes the constraints along */
	[a removeFromSuperview]; EQ(r.constraints.count, 0); OK(!width.active);
}

static void unflipped(void) {
	Box *r = root(100, 100), *a = box(20, 10);
	r->flipped = NO;
	[r addSubview:a];
	[NSLayoutConstraint activateConstraints:@[ [a.topAnchor constraintEqualToAnchor:r.topAnchor constant:5], [a.leftAnchor constraintEqualToAnchor:r.leftAnchor constant:7] ]];
	[r layoutSubtreeIfNeeded];
	FRAME(a, 7, 85, 20, 10);
	/* alignment rectangles, not frames, are what constraints relate */
	a->insets = NSEdgeInsetsMake(1, 2, 3, 4); [a invalidateIntrinsicContentSize];
	[r layoutSubtreeIfNeeded];
	FRAME(a, 5, 82, 26, 14);
	OK(NSEqualRects([a alignmentRectForFrame:NSMakeRect(5, 82, 26, 14)], NSMakeRect(7, 85, 20, 10)));
	OK(NSEqualRects([a frameForAlignmentRect:NSMakeRect(7, 85, 20, 10)], NSMakeRect(5, 82, 26, 14)));
}

static void rejects(void) {
	NSView *a = root(1, 1), *b = root(1, 1);
	THROWS(NSInvalidArgumentException, [NSLayoutConstraint constraintWithItem:a attribute:NSLayoutAttributeLeft relatedBy:0 toItem:b attribute:NSLayoutAttributeTop multiplier:1 constant:0]);
	THROWS(NSInvalidArgumentException, [NSLayoutConstraint constraintWithItem:a attribute:NSLayoutAttributeWidth relatedBy:0 toItem:nil attribute:NSLayoutAttributeWidth multiplier:1 constant:0]);
	THROWS(NSInvalidArgumentException, [NSLayoutConstraint constraintWithItem:a attribute:NSLayoutAttributeLeft relatedBy:0 toItem:nil attribute:NSLayoutAttributeNotAnAttribute multiplier:1 constant:0]);
	NSLayoutConstraint *c = [a.leftAnchor constraintEqualToAnchor:b.leftAnchor];
	THROWS(NSGenericException, c.active = YES);
	OK(!c.active);
	Box *r = root(50, 50); NSView *v = box(5, 5); [r addSubview:v];
	c = [v.leftAnchor constraintEqualToAnchor:r.leftAnchor]; c.active = YES;
	OK([r.constraints containsObject:c]);
	THROWS(NSInternalInconsistencyException, c.priority = 500);
	EQ(c.priority, 1000);
	c.active = NO; c.priority = 500; c.active = YES; c.priority = 600; EQ(c.priority, 600);
}

static void priorities(void) {
	Box *r = root(100, 50), *a = box(80, 10), *b = box(60, 10);
	[r addSubview:a]; [r addSubview:b];
	[NSLayoutConstraint activateConstraints:[NSLayoutConstraint constraintsWithVisualFormat:@"|[a][b]|" options:NSLayoutFormatAlignAllTop metrics:nil views:NSDictionaryOfVariableBindings(a, b)]];
	[a.topAnchor constraintEqualToAnchor:r.topAnchor].active = YES;
	/* too little room: the one that resists less gives way */
	[a setContentCompressionResistancePriority:751 forOrientation:0];
	[r layoutSubtreeIfNeeded];
	FRAME(a, 0, 0, 80, 10); FRAME(b, 80, 0, 20, 10);
	[b setContentCompressionResistancePriority:752 forOrientation:0];
	[r layoutSubtreeIfNeeded];
	FRAME(a, 0, 0, 40, 10); FRAME(b, 40, 0, 60, 10);
	/* too much: the one that hugs less grows */
	[a setContentHuggingPriority:251 forOrientation:0];
	[r setFrameSize:NSMakeSize(200, 50)]; [r layoutSubtreeIfNeeded];
	FRAME(a, 0, 0, 80, 10); FRAME(b, 80, 0, 120, 10);
	/* optional constraints are met as far as possible, required inequalities in full */
	NSLayoutConstraint *want = [b.widthAnchor constraintEqualToConstant:500]; want.priority = 900; want.active = YES;
	[a.widthAnchor constraintGreaterThanOrEqualToConstant:30].active = YES;
	[r layoutSubtreeIfNeeded];
	FRAME(a, 0, 0, 30, 10); FRAME(b, 30, 0, 170, 10);
	EQ(r.fittingSize.height, 0);
	[r.bottomAnchor constraintGreaterThanOrEqualToAnchor:a.bottomAnchor].active = YES;
	NEAR(r.fittingSize.width, 580, 0.01); NEAR(r.fittingSize.height, 10, 0.01);
}

static void anchors(void) {
	Box *r = root(300, 200), *a = box(40, 20), *b = box(60, 30);
	a->baseline = 4; b->baseline = 9;
	[r addSubview:a]; [r addSubview:b];
	[NSLayoutConstraint activateConstraints:@[
		[a.centerXAnchor constraintEqualToAnchor:r.centerXAnchor constant:10],
		[a.centerYAnchor constraintEqualToAnchor:r.centerYAnchor],
		[b.lastBaselineAnchor constraintEqualToAnchor:a.lastBaselineAnchor],
		[b.leadingAnchor constraintEqualToSystemSpacingAfterAnchor:a.trailingAnchor multiplier:2],
		[b.heightAnchor constraintEqualToAnchor:a.heightAnchor multiplier:1.5 constant:1] ]];
	[r layoutSubtreeIfNeeded];
	FRAME(a, 140, 90, 40, 20);
	FRAME(b, 196, 84, 60, 31); /* bottom 115, baseline 106 as 110 - 4 */
	NSLayoutDimension *d = [a.leftAnchor anchorWithOffsetToAnchor:b.rightAnchor];
	OK([d isKindOfClass:[NSLayoutDimension class]]);
	NSLayoutConstraint *c = [d constraintEqualToConstant:200]; c.active = YES;
	[b setContentCompressionResistancePriority:1 forOrientation:0]; [b setContentHuggingPriority:1 forOrientation:0];
	[r layoutSubtreeIfNeeded];
	FRAME(b, 196, 84, 144, 31);
	OK([a.leftAnchor isEqual:a.leftAnchor] && ![a.leftAnchor isEqual:b.leftAnchor]);
	OK(a.leftAnchor.item == a);
	THROWS(NSInvalidArgumentException, [a.leftAnchor constraintEqualToAnchor:(id)a.topAnchor]);
}

static void guides(void) {
	Box *r = root(300, 100), *a = box(50, 20), *b = box(50, 20);
	NSLayoutGuide *g = [[NSLayoutGuide new] autorelease], *h = [[NSLayoutGuide new] autorelease];
	[r addSubview:a]; [r addSubview:b];
	[r addLayoutGuide:g]; [r addLayoutGuide:h];
	OK(g.owningView == r); EQ(r.layoutGuides.count, 2);
	NSDictionary *views = NSDictionaryOfVariableBindings(a, b, g, h);
	[NSLayoutConstraint activateConstraints:[NSLayoutConstraint constraintsWithVisualFormat:@"|[a(50)][g][b(50)][h(==g)]|" options:0 metrics:nil views:views]];
	[a.topAnchor constraintEqualToAnchor:r.layoutMarginsGuide.topAnchor].active = YES;
	[b.bottomAnchor constraintEqualToAnchor:r.safeAreaLayoutGuide.bottomAnchor].active = YES;
	r.additionalSafeAreaInsets = NSEdgeInsetsMake(1, 2, 3, 4);
	[r layoutSubtreeIfNeeded];
	FRAME(a, 0, 21, 50, 20); FRAME(b, 150, 77, 50, 20);
	NEAR(g.frame.size.width, 100, 0.01); NEAR(h.frame.origin.x, 200, 0.01);
	OK(NSEqualRects(r.safeAreaRect, NSMakeRect(2, 1, 294, 96)));
	[r removeLayoutGuide:g]; EQ(r.layoutGuides.count, 1); OK(g.owningView == nil);
	for (NSLayoutConstraint *c in r.constraints) OK(c.firstItem != g && c.secondItem != g);
}

static void visual(void) {
	Box *r = root(300, 200), *one = box(NONE, NONE), *two = box(30, 40);
	[r addSubview:one]; [r addSubview:two];
	NSDictionary *views = NSDictionaryOfVariableBindings(one, two), *metrics = @{ @"gap": @12, @"high": @30, @"p": @600 };
	OK(views.count == 2 && views[@"two"] == two);
	[r addConstraints:[NSLayoutConstraint constraintsWithVisualFormat:@"H:|-[one(>=20,<=400)]-gap-[two(50)]-(10)-|" options:NSLayoutFormatAlignAllCenterY metrics:metrics views:views]];
	[r addConstraints:[NSLayoutConstraint constraintsWithVisualFormat:@"V:|-25-[one(high)]" options:0 metrics:metrics views:views]];
	[r layoutSubtreeIfNeeded];
	FRAME(one, 20, 25, 208, 30); FRAME(two, 240, 20, 50, 40);
	NSArray *c = [NSLayoutConstraint constraintsWithVisualFormat:@"[one]-(>=8,<=gap@p)-[two]" options:0 metrics:metrics views:views];
	EQ(c.count, 2); EQ([c[1] priority], 600); EQ([c[1] constant], 12); EQ([c[1] relation], NSLayoutRelationLessThanOrEqual); EQ([c[0] constant], 8);
	c = [NSLayoutConstraint constraintsWithVisualFormat:@"[one]-[two]" options:0 metrics:nil views:views];
	EQ(c.count, 1); EQ([c[0] constant], 8);
	c = [NSLayoutConstraint constraintsWithVisualFormat:@"V:[one(two)]" options:0 metrics:nil views:views];
	EQ([c[0] firstAttribute], NSLayoutAttributeHeight); OK([c[0] secondItem] == two);
	for (NSString *bad in @[ @"", @"[none]", @"[one", @"|-x-[one]", @"[one]-", @"[one(]", @"[one]two" ])
		THROWS(NSInvalidArgumentException, [NSLayoutConstraint constraintsWithVisualFormat:bad options:0 metrics:nil views:views]);
	THROWS(NSInvalidArgumentException, [NSLayoutConstraint constraintsWithVisualFormat:@"[one][two]" options:NSLayoutFormatAlignAllLeft metrics:nil views:views]);
}

static void masks(void) {
	/* a view placed by its autoresizing mask among constrained ones */
	Box *r = root(200, 100), *a = box(NONE, NONE);
	NSView *m = [[[NSView alloc] initWithFrame:NSMakeRect(10, 10, 100, 20)] autorelease];
	m.autoresizingMask = NSViewWidthSizable;
	[r addSubview:m]; [r addSubview:a];
	[NSLayoutConstraint activateConstraints:@[ [a.leftAnchor constraintEqualToAnchor:m.leftAnchor], [a.widthAnchor constraintEqualToAnchor:m.widthAnchor], [a.topAnchor constraintEqualToAnchor:m.bottomAnchor constant:5], [a.heightAnchor constraintEqualToConstant:10] ]];
	[r layoutSubtreeIfNeeded];
	FRAME(m, 10, 10, 100, 20); FRAME(a, 10, 35, 100, 10);
	[r setFrameSize:NSMakeSize(260, 100)]; [r layoutSubtreeIfNeeded];
	FRAME(m, 10, 10, 160, 20); FRAME(a, 10, 35, 160, 10);
	[m setFrame:NSMakeRect(20, 0, 50, 30)]; [r layoutSubtreeIfNeeded];
	FRAME(a, 20, 35, 50, 10);
}

static void conflict(void) {
	Box *r = root(100, 100), *a = box(NONE, NONE);
	[r addSubview:a];
	NSLayoutConstraint *w = [a.widthAnchor constraintEqualToConstant:40], *x = [a.widthAnchor constraintEqualToConstant:60];
	[NSLayoutConstraint activateConstraints:@[ w, x, [a.leftAnchor constraintEqualToAnchor:r.leftAnchor constant:3], [a.heightAnchor constraintEqualToConstant:5], [a.topAnchor constraintEqualToAnchor:r.topAnchor] ]];
	[r layoutSubtreeIfNeeded];
	/* one of the two gives way, the rest of the layout stands */
	OK(a.frame.size.width == 40 || a.frame.size.width == 60);
	EQ(a.frame.origin.x, 3);
	w.active = NO; [r layoutSubtreeIfNeeded]; FRAME(a, 3, 0, 60, 5);
}

static void stack(void) {
	Box *a = box(30, 10), *b = box(50, 20), *c = box(20, 30);
	NSStackView *s = [NSStackView stackViewWithViews:@[ a, b, c ]];
	EQ(s.orientation, 0); EQ(s.spacing, 8); EQ(s.alignment, NSLayoutAttributeCenterY); EQ(s.distribution, NSStackViewDistributionFill); OK(s.detachesHiddenViews);
	EQ(s.arrangedSubviews.count, 3); OK(a.superview == s);
	OK(NSEqualSizes(s.fittingSize, NSMakeSize(116, 30)));
	Box *r = root(300, 200); [r addSubview:s];
	[NSLayoutConstraint activateConstraints:@[ [s.leftAnchor constraintEqualToAnchor:r.leftAnchor], [s.topAnchor constraintEqualToAnchor:r.topAnchor] ]];
	NSLayoutConstraint *w = [s.widthAnchor constraintEqualToConstant:156];
	[r layoutSubtreeIfNeeded];
	FRAME(s, 0, 0, 116, 30); FRAME(a, 0, 10, 30, 10); FRAME(b, 38, 5, 50, 20); FRAME(c, 96, 0, 20, 30);
	b.hidden = YES; [r layoutSubtreeIfNeeded];
	FRAME(s, 0, 0, 58, 30); FRAME(c, 38, 0, 20, 30); EQ(s.detachedViews.count, 1);
	b.hidden = NO; [s setCustomSpacing:20 afterView:a]; EQ([s customSpacingAfterView:a], 20); EQ(s.detachedViews.count, 0);
	s.alignment = NSLayoutAttributeTop; s.edgeInsets = NSEdgeInsetsMake(1, 2, 3, 4); [r layoutSubtreeIfNeeded];
	FRAME(s, 0, 0, 134, 34); FRAME(a, 2, 23, 30, 10); FRAME(b, 52, 13, 50, 20);
	[s setCustomSpacing:NSStackViewSpacingUseDefault afterView:a]; s.edgeInsets = NSEdgeInsetsMake(0, 0, 0, 0);
	w.active = YES; s.distribution = NSStackViewDistributionFillEqually; w.constant = 166; [r layoutSubtreeIfNeeded];
	NEAR(a.frame.size.width, 50, 0.01); NEAR(b.frame.size.width, 50, 0.01); NEAR(c.frame.origin.x, 116, 0.01);
	s.distribution = NSStackViewDistributionEqualSpacing; w.constant = 200; [r layoutSubtreeIfNeeded];
	NEAR(b.frame.origin.x, 80, 0.01); NEAR(c.frame.origin.x, 180, 0.01); NEAR(b.frame.size.width, 50, 0.01);
	s.distribution = NSStackViewDistributionFillProportionally; w.constant = 216; [r layoutSubtreeIfNeeded];
	NEAR(a.frame.size.width, 60, 1.01); NEAR(b.frame.size.width, 100, 1.01); NEAR(c.frame.size.width, 40, 1.01);
	[s removeArrangedSubview:b]; EQ(s.arrangedSubviews.count, 2); OK(b.superview == s);
	[c removeFromSuperview]; EQ(s.arrangedSubviews.count, 1);

	s = [[[NSStackView alloc] initWithFrame:NSMakeRect(0, 0, 200, 100)] autorelease];
	EQ(s.distribution, NSStackViewDistributionGravityAreas);
	a = box(30, 10); b = box(50, 20); c = box(20, 30);
	[s addView:a inGravity:NSStackViewGravityLeading]; [s addView:c inGravity:NSStackViewGravityTrailing]; [s addView:b inGravity:NSStackViewGravityCenter];
	EQ([s viewsInGravity:NSStackViewGravityCenter].count, 1); SAME(s.views, @[ a, b, c ]);
	[a setContentHuggingPriority:300 forOrientation:0]; [b setContentHuggingPriority:300 forOrientation:0]; [c setContentHuggingPriority:300 forOrientation:0];
	[s layoutSubtreeIfNeeded];
	NEAR(a.frame.origin.x, 0, 0.01); NEAR(b.frame.origin.x, 75, 0.01); NEAR(c.frame.origin.x, 180, 0.01);
	NSStackView *v = [NSStackView stackViewWithViews:@[ box(10, 10), box(40, 20) ]];
	v.orientation = NSUserInterfaceLayoutOrientationVertical; EQ(v.alignment, NSLayoutAttributeCenterX);
	v.alignment = NSLayoutAttributeLeading; v.spacing = 3;
	OK(NSEqualSizes(v.fittingSize, NSMakeSize(40, 33)));
	[v setFrameSize:v.fittingSize]; [v layoutSubtreeIfNeeded];
	FRAME(v.arrangedSubviews[0], 0, 23, 10, 10); FRAME(v.arrangedSubviews[1], 0, 0, 40, 20);
}

static void grid(void) {
	Box *a = box(30, 10), *b = box(50, 20), *c = box(40, 30), *d = box(10, 10);
	NSGridView *g = [NSGridView gridViewWithViews:@[ @[ a, b ], @[ c, d ] ]];
	EQ(g.numberOfRows, 2); EQ(g.numberOfColumns, 2); OK([g cellAtColumnIndex:1 rowIndex:0].contentView == b); OK([g cellForView:c].row == [g rowAtIndex:1]);
	g.rowSpacing = 4; g.columnSpacing = 5;
	OK(NSEqualSizes(g.fittingSize, NSMakeSize(95, 54)));
	[g setFrameSize:g.fittingSize]; [g columnAtIndex:1].xPlacement = NSGridCellPlacementTrailing; [g rowAtIndex:1].yPlacement = NSGridCellPlacementCenter;
	[g layoutSubtreeIfNeeded];
	FRAME(a, 0, 44, 30, 10); FRAME(b, 45, 34, 50, 20); FRAME(c, 0, 0, 40, 30); FRAME(d, 85, 10, 10, 10);
	[g columnAtIndex:0].width = 60; [g cellAtColumnIndex:0 rowIndex:0].xPlacement = NSGridCellPlacementFill;
	OK(NSEqualSizes(g.fittingSize, NSMakeSize(115, 54)));
	[g rowAtIndex:1].hidden = YES;
	OK(NSEqualSizes(g.fittingSize, NSMakeSize(115, 20))); OK(c.hidden && d.hidden);
	[g rowAtIndex:1].hidden = NO; [g setFrameSize:g.fittingSize]; [g layoutSubtreeIfNeeded];
	OK(!c.hidden); NEAR(a.frame.size.width, 60, 0.01);
	Box *wide = box(200, 5); [g addRowWithViews:@[ wide ]]; [g mergeCellsInHorizontalRange:NSMakeRange(0, 2) verticalRange:NSMakeRange(2, 1)];
	OK([g cellAtColumnIndex:1 rowIndex:2].contentView == wide); EQ(g.fittingSize.width, 200);
	[g removeRowAtIndex:0]; EQ(g.numberOfRows, 2); OK(a.superview == nil);
}

static void controls(void) {
	NSTextField *label = [[[NSTextField alloc] initWithFrame:NSZeroRect] autorelease];
	label.editable = NO; label.bordered = NO; label.bezeled = NO; label.stringValue = @"Tempo";
	NSSize small = label.intrinsicContentSize;
	OK(small.width > 10 && small.height > 8);
	label.stringValue = @"Tempo and time signature";
	OK(label.intrinsicContentSize.width > small.width * 2); EQ(label.intrinsicContentSize.height, small.height);
	label.editable = YES; EQ(label.intrinsicContentSize.width, NONE);
	NSButton *button = [[[NSButton alloc] initWithFrame:NSZeroRect] autorelease];
	button.translatesAutoresizingMaskIntoConstraints = NO; button.title = @"OK";
	NSSize ok = button.intrinsicContentSize; button.title = @"Bounce in Place"; OK(button.intrinsicContentSize.width > ok.width);
	Box *r = root(400, 100); [r addSubview:button];
	[NSLayoutConstraint activateConstraints:@[ [button.leftAnchor constraintEqualToAnchor:r.leftAnchor], [button.topAnchor constraintEqualToAnchor:r.topAnchor] ]];
	[r layoutSubtreeIfNeeded]; NEAR(button.frame.size.width, button.intrinsicContentSize.width, 1);
	button.title = @"OK"; [r layoutSubtreeIfNeeded]; NEAR(button.frame.size.width, ok.width, 1);
	NSSlider *slider = [[[NSSlider alloc] initWithFrame:NSMakeRect(0, 0, 100, 20)] autorelease];
	EQ(slider.intrinsicContentSize.width, NONE); OK(slider.intrinsicContentSize.height > 0);
}

static void windows(void) {
	NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(100, 100, 200, 100) styleMask:NSTitledWindowMask | NSResizableWindowMask backing:NSBackingStoreBuffered defer:NO];
	w.releasedWhenClosed = NO;
	Box *a = box(120, 40);
	[w.contentView addSubview:a];
	[NSLayoutConstraint activateConstraints:[NSLayoutConstraint constraintsWithVisualFormat:@"|-10-[a]-10-|" options:0 metrics:nil views:NSDictionaryOfVariableBindings(a)]];
	[a.topAnchor constraintEqualToAnchor:[w.contentView topAnchor] constant:10].active = YES;
	[w layoutIfNeeded];
	NEAR(a.frame.size.width, 180, 0.01);
	[w setContentSize:NSMakeSize(300, 150)]; [w layoutIfNeeded]; NEAR(a.frame.size.width, 280, 0.01);
	/* content that needs more than the window has makes it grow */
	CGFloat top = NSMaxY(w.frame);
	[a.widthAnchor constraintGreaterThanOrEqualToConstant:400].active = YES;
	[a.heightAnchor constraintEqualToConstant:40].active = YES;
	[w layoutIfNeeded];
	NEAR([w.contentView frame].size.width, 420, 0.01); NEAR(a.frame.size.width, 400, 0.01); NEAR(NSMaxY(w.frame), top, 0.01);
	[w makeKeyAndOrderFront:nil];
	a.needsLayout = YES; a->layouts = 0; [w displayIfNeeded]; EQ(a->layouts, 1);
	[w close]; [w release];
}

static void archives(void) {
	Box *r = root(200, 100); NSView *a = box(30, 10); [r addSubview:a];
	NSLayoutConstraint *c = [a.leadingAnchor constraintEqualToAnchor:r.leadingAnchor constant:12]; c.identifier = @"lead"; c.active = YES;
	[a.topAnchor constraintLessThanOrEqualToAnchor:r.topAnchor constant:9].active = YES;
	NSArray *both = [NSKeyedUnarchiver unarchiveObjectWithData:[NSKeyedArchiver archivedDataWithRootObject:@[ r, a, r.constraints ]]];
	NSLayoutConstraint *back = [both[2] count] ? both[2][0] : nil;
	SAME(back.identifier, @"lead"); EQ(back.constant, 12); EQ(back.firstAttribute, NSLayoutAttributeLeading); OK(back.firstItem == both[1] && back.secondItem == both[0]);
	EQ([both[2][1] relation], NSLayoutRelationLessThanOrEqual);
}

static void many(void) {
	/* a mixer: 60 channel strips of 8 controls each */
	Box *r = root(3000, 600); NSMutableArray *strips = [NSMutableArray array];
	for (int i = 0; i < 60; i++) {
		NSMutableArray *views = [NSMutableArray array];
		for (int j = 0; j < 8; j++) [views addObject:box(40, 20 + j)];
		NSStackView *s = [NSStackView stackViewWithViews:views]; s.orientation = 1; s.spacing = 2; [strips addObject:s];
	}
	NSStackView *all = [NSStackView stackViewWithViews:strips]; all.spacing = 4; all.alignment = NSLayoutAttributeTop;
	[r addSubview:all];
	[NSLayoutConstraint activateConstraints:@[ [all.leftAnchor constraintEqualToAnchor:r.leftAnchor], [all.topAnchor constraintEqualToAnchor:r.topAnchor] ]];
	NSTimeInterval t = [NSDate timeIntervalSinceReferenceDate]; [r layoutSubtreeIfNeeded]; t = [NSDate timeIntervalSinceReferenceDate] - t;
	printf("layout of 540 views took %.0f ms\n", t * 1000);
	NEAR(all.frame.size.width, 60 * 44 - 4, 0.01); NEAR([strips[59] frame].origin.x, 59 * 44, 0.01); NEAR(all.frame.size.height, 188 + 14, 0.01);
	OK(t < 20);
}

int main(void) {
	@autoreleasepool {
		setvbuf(stdout, NULL, _IOLBF, 0);
		[NSApplication sharedApplication];
		OBJC_CASE(constants); OBJC_CASE(equation); OBJC_CASE(unflipped); OBJC_CASE(rejects); OBJC_CASE(priorities); OBJC_CASE(anchors);
		OBJC_CASE(guides); OBJC_CASE(visual); OBJC_CASE(masks); OBJC_CASE(conflict); OBJC_CASE(stack); OBJC_CASE(grid); OBJC_CASE(controls);
		OBJC_CASE(windows); OBJC_CASE(archives); OBJC_CASE(many);
	}
	return CHECK_DONE();
}
