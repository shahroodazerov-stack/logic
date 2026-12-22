/* LINK: ApplicationServices CoreGraphics CoreFoundation */
/* Offscreen CoreGraphics drawing compared with values computed from the
 * documented compositing, coverage and geometry rules. */
#include <ApplicationServices/ApplicationServices.h>
#include <stdlib.h>
#include "check.h"

#define W 32
#define H 32
typedef struct { CGContextRef c; unsigned char *p; size_t row; } Bitmap;

static CGColorSpaceRef rgb(void) { static CGColorSpaceRef s; if (!s) s = CGColorSpaceCreateDeviceRGB(); return s; }
static Bitmap make(size_t w, size_t h, CGBitmapInfo info) {
	Bitmap b; b.row = w * 4 + 16;
	b.p = calloc(h, b.row);
	b.c = CGBitmapContextCreate(b.p, w, h, 8, b.row, rgb(), info);
	return b;
}
static void done(Bitmap b) { CGContextRelease(b.c); free(b.p); }
/* x, y in the context's own bottom-left coordinates. */
static unsigned char *px(Bitmap b, int x, int y) { return b.p + (CGBitmapContextGetHeight(b.c) - 1 - y) * b.row + x * 4; }
#define RGBA kCGImageAlphaPremultipliedLast
static int is(Bitmap b, int x, int y, int r, int g, int bl, int a, int tol) {
	CGContextFlush(b.c);
	unsigned char *p = px(b, x, y);
	int ok = abs(p[0] - r) <= tol && abs(p[1] - g) <= tol && abs(p[2] - bl) <= tol && abs(p[3] - a) <= tol;
	if (!ok) printf("  (%d,%d) = %d,%d,%d,%d want %d,%d,%d,%d\n", x, y, p[0], p[1], p[2], p[3], r, g, bl, a);
	return ok;
}
#define PX(b, x, y, r, g, bl, a, tol) CHECK(is(b, x, y, r, g, bl, a, tol), "%s", "pixel")

static void formats(void) {
	struct { CGBitmapInfo info; int r, g, b, a; } f[] = {
		{kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big, 0, 1, 2, 3},
		{kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Big, 1, 2, 3, 0},
		{kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little, 2, 1, 0, 3},
		{kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little, 2, 1, 0, -1},
		{kCGImageAlphaNoneSkipLast, 0, 1, 2, -1},
	};
	for (int i = 0; i < 5; i++) {
		Bitmap b = make(4, 4, f[i].info);
		CHECK(b.c != NULL, "format %d", i);
		if (!b.c) continue;
		CGContextSetRGBFillColor(b.c, 1, 0.2, 0.4, 1);
		CGContextFillRect(b.c, CGRectMake(1, 1, 2, 2));
		CGContextFlush(b.c);
		unsigned char *p = px(b, 1, 1);
		CHECK_NEAR(p[f[i].r], 255, 0); CHECK_NEAR(p[f[i].g], 51, 1); CHECK_NEAR(p[f[i].b], 102, 1);
		if (f[i].a >= 0) CHECK_EQ(p[f[i].a], 255);
		p = px(b, 0, 0);
		CHECK_EQ(p[f[i].r], 0);
		CHECK_EQ(CGBitmapContextGetWidth(b.c), 4); CHECK_EQ(CGBitmapContextGetBytesPerRow(b.c), b.row);
		CHECK_EQ(CGBitmapContextGetBitmapInfo(b.c), f[i].info);
		CHECK(CGBitmapContextGetData(b.c) == b.p);
		done(b);
	}
	CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
	unsigned char g[16] = {0};
	CGContextRef c = CGBitmapContextCreate(g, 4, 4, 8, 4, gray, kCGImageAlphaNone);
	CHECK(c != NULL);
	if (c) { CGContextSetGrayFillColor(c, 0.6, 1); CGContextFillRect(c, CGRectMake(0, 0, 4, 1)); CGContextFlush(c);
		CHECK_NEAR(g[12], 153, 1); CHECK_EQ(g[0], 0); CGContextRelease(c); }
	unsigned char m[16] = {0};
	c = CGBitmapContextCreate(m, 4, 4, 8, 4, NULL, kCGImageAlphaOnly);
	CHECK(c != NULL);
	if (c) { CGContextSetAlpha(c, 0.5); CGContextFillRect(c, CGRectMake(0, 3, 4, 1)); CGContextFlush(c);
		CHECK_NEAR(m[0], 128, 1); CHECK_EQ(m[12], 0); CGContextRelease(c); }
	/* Documented unsupported combination: 8-bit RGB without padding. */
	CHECK(CGBitmapContextCreate(NULL, 4, 4, 8, 0, rgb(), kCGImageAlphaNone) == NULL);
	CHECK(CGBitmapContextCreate(NULL, 4, 4, 8, 2, rgb(), RGBA) == NULL, "short row");
	c = CGBitmapContextCreate(NULL, 4, 4, 8, 0, rgb(), RGBA);
	CHECK(c && CGBitmapContextGetData(c) && CGBitmapContextGetBytesPerRow(c) >= 16);
	CGContextRelease(c);
	CGColorSpaceRelease(gray);
}

static int released;
static void release_data(void *info, void *data) { released += info == &released && data != NULL; free(data); }
static void owned_data(void) {
	CGContextRef c = CGBitmapContextCreateWithData(calloc(4, 16), 4, 4, 8, 16, rgb(), RGBA, release_data, &released);
	CHECK(c != NULL);
	CGContextRelease(c);
	CHECK_EQ(released, 1);
}

static void rects(void) {
	Bitmap b = make(W, H, RGBA);
	CGContextSetRGBFillColor(b.c, 1, 0, 0, 1);
	CGContextFillRect(b.c, CGRectMake(4, 6, 8, 5));
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		int in = x >= 4 && x < 12 && y >= 6 && y < 11;
		PX(b, x, y, in ? 255 : 0, 0, 0, in ? 255 : 0, 0);
	}
	/* Half coverage on each side of a half-pixel aligned rect. */
	CGContextClearRect(b.c, CGRectMake(0, 0, W, H));
	PX(b, 5, 7, 0, 0, 0, 0, 0);
	CGContextFillRect(b.c, CGRectMake(4.5, 4, 4, 4));
	PX(b, 4, 5, 128, 0, 0, 128, 10); PX(b, 5, 5, 255, 0, 0, 255, 0); PX(b, 8, 5, 128, 0, 0, 128, 10); PX(b, 9, 5, 0, 0, 0, 0, 0);
	CGContextSetShouldAntialias(b.c, false);
	CGContextFillRect(b.c, CGRectMake(20.25, 20.25, 2, 2));
	PX(b, 20, 20, 255, 0, 0, 255, 0); PX(b, 22, 22, 0, 0, 0, 0, 0);
	done(b);
}

static void stroke(void) {
	Bitmap b = make(W, H, RGBA);
	CGContextSetRGBStrokeColor(b.c, 0, 0, 1, 1);
	CGContextSetLineWidth(b.c, 2);
	CGContextStrokeRect(b.c, CGRectMake(5, 5, 10, 10));
	PX(b, 4, 4, 0, 0, 255, 255, 0); PX(b, 5, 10, 0, 0, 255, 255, 0); PX(b, 6, 10, 0, 0, 0, 0, 0); PX(b, 3, 10, 0, 0, 0, 0, 0);
	PX(b, 15, 15, 0, 0, 255, 255, 0); PX(b, 10, 10, 0, 0, 0, 0, 0);
	/* caps */
	CGContextSetLineWidth(b.c, 4);
	CGContextMoveToPoint(b.c, 22, 8); CGContextAddLineToPoint(b.c, 26, 8); CGContextStrokePath(b.c);
	PX(b, 21, 8, 0, 0, 0, 0, 0); PX(b, 22, 8, 0, 0, 255, 255, 0);
	CGContextSetLineCap(b.c, kCGLineCapSquare);
	CGContextMoveToPoint(b.c, 22, 20); CGContextAddLineToPoint(b.c, 26, 20); CGContextStrokePath(b.c);
	PX(b, 20, 20, 0, 0, 255, 255, 0); PX(b, 27, 21, 0, 0, 255, 255, 0); PX(b, 19, 20, 0, 0, 0, 0, 0);
	/* dash: 3 on, 2 off */
	CGFloat dash[] = {3, 2};
	CGContextSetLineCap(b.c, kCGLineCapButt); CGContextSetLineWidth(b.c, 1); CGContextSetLineDash(b.c, 0, dash, 2);
	CGContextMoveToPoint(b.c, 0, 28.5); CGContextAddLineToPoint(b.c, 20, 28.5); CGContextStrokePath(b.c);
	for (int x = 0; x < 20; x++) PX(b, x, 28, 0, 0, x % 5 < 3 ? 255 : 0, x % 5 < 3 ? 255 : 0, 1);
	done(b);
}

static void state_and_transform(void) {
	Bitmap b = make(W, H, RGBA);
	CGContextSetRGBFillColor(b.c, 0, 1, 0, 1);
	CGContextSaveGState(b.c);
	CGContextTranslateCTM(b.c, 16, 16); CGContextRotateCTM(b.c, M_PI_2); CGContextScaleCTM(b.c, 2, 1);
	CGPoint p = CGContextConvertPointToDeviceSpace(b.c, CGPointMake(3, 1));
	CHECK_NEAR(p.x, 15, 1e-9); CHECK_NEAR(p.y, 22, 1e-9);
	CGContextSetRGBFillColor(b.c, 1, 0, 0, 1);
	CGContextFillRect(b.c, CGRectMake(0, 0, 4, 3)); /* maps to x 13..16, y 16..24 */
	CGContextRestoreGState(b.c);
	PX(b, 13, 16, 255, 0, 0, 255, 1); PX(b, 15, 23, 255, 0, 0, 255, 1); PX(b, 16, 16, 0, 0, 0, 0, 1); PX(b, 15, 24, 0, 0, 0, 0, 1);
	CGAffineTransform t = CGContextGetCTM(b.c);
	CHECK(CGAffineTransformIsIdentity(t));
	CGContextFillRect(b.c, CGRectMake(0, 0, 1, 1));
	PX(b, 0, 0, 0, 255, 0, 255, 0);
	done(b);
}

static void clipping(void) {
	Bitmap b = make(W, H, RGBA);
	CGContextSetRGBFillColor(b.c, 1, 1, 1, 1);
	CGContextSaveGState(b.c);
	CGContextClipToRect(b.c, CGRectMake(2, 2, 10, 10));
	CGContextClipToRect(b.c, CGRectMake(8, 0, 20, 6));
	CGRect box = CGContextGetClipBoundingBox(b.c);
	CHECK(CGRectEqualToRect(box, CGRectMake(8, 2, 4, 4)), "%g %g %g %g", box.origin.x, box.origin.y, box.size.width, box.size.height);
	CGContextFillRect(b.c, CGRectMake(0, 0, W, H));
	CGContextRestoreGState(b.c);
	int n = 0;
	CGContextFlush(b.c);
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) n += px(b, x, y)[3] == 255;
	CHECK_EQ(n, 16); PX(b, 8, 2, 255, 255, 255, 255, 0); PX(b, 12, 2, 0, 0, 0, 0, 0);
	/* even-odd ring */
	CGContextSaveGState(b.c);
	CGContextAddRect(b.c, CGRectMake(14, 14, 12, 12)); CGContextAddRect(b.c, CGRectMake(17, 17, 6, 6));
	CGContextEOClip(b.c);
	CGContextFillRect(b.c, CGRectMake(0, 0, W, H));
	CGContextRestoreGState(b.c);
	PX(b, 15, 20, 255, 255, 255, 255, 0); PX(b, 20, 20, 0, 0, 0, 0, 0); PX(b, 24, 20, 255, 255, 255, 255, 0);
	/* mask clip: image mask whose left half paints */
	unsigned char m[4] = {255, 255, 0, 0};
	CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
	CGDataProviderRef d = CGDataProviderCreateWithData(NULL, m, 4, NULL);
	CGImageRef mask = CGImageCreate(4, 1, 8, 8, 4, gray, kCGImageAlphaNone, d, NULL, false, kCGRenderingIntentDefault);
	CGContextClearRect(b.c, CGRectMake(0, 0, W, H));
	CGContextSaveGState(b.c);
	CGContextClipToMask(b.c, CGRectMake(0, 0, 16, 8), mask);
	CGContextFillRect(b.c, CGRectMake(0, 0, W, H));
	CGContextRestoreGState(b.c);
	PX(b, 2, 4, 255, 255, 255, 255, 1); PX(b, 13, 4, 0, 0, 0, 0, 1); PX(b, 20, 4, 0, 0, 0, 0, 1); PX(b, 2, 12, 0, 0, 0, 0, 1);
	CGImageRelease(mask); CGDataProviderRelease(d); CGColorSpaceRelease(gray);
	done(b);
}

/* PDF 32000 blend and compositing formulas on unpremultiplied values. */
static double sep(CGBlendMode m, double b, double s) {
	switch (m) {
	case kCGBlendModeNormal: return s;
	case kCGBlendModeMultiply: return b * s;
	case kCGBlendModeScreen: return b + s - b * s;
	case kCGBlendModeOverlay: return b <= .5 ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
	case kCGBlendModeDarken: return fmin(b, s);
	case kCGBlendModeLighten: return fmax(b, s);
	case kCGBlendModeColorDodge: return b == 0 ? 0 : s >= 1 ? 1 : fmin(1, b / (1 - s));
	case kCGBlendModeColorBurn: return b >= 1 ? 1 : s <= 0 ? 0 : 1 - fmin(1, (1 - b) / s);
	case kCGBlendModeHardLight: return s <= .5 ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
	case kCGBlendModeSoftLight: { double d = b <= .25 ? ((16 * b - 12) * b + 4) * b : sqrt(b); return s <= .5 ? b - (1 - 2 * s) * b * (1 - b) : b + (2 * s - 1) * (d - b); }
	case kCGBlendModeDifference: return fabs(b - s);
	default: return b + s - 2 * b * s;
	}
}
static void blend_modes(void) {
	double D[3] = {.8, .3, .1}, da = .6, S[3] = {.2, .7, .5}, sa = .5;
	for (CGBlendMode m = kCGBlendModeNormal; m <= kCGBlendModeExclusion; m++) {
		Bitmap b = make(2, 2, RGBA);
		CGContextSetRGBFillColor(b.c, D[0], D[1], D[2], da); CGContextFillRect(b.c, CGRectMake(0, 0, 2, 2));
		CGContextSetBlendMode(b.c, m);
		CGContextSetRGBFillColor(b.c, S[0], S[1], S[2], sa); CGContextFillRect(b.c, CGRectMake(0, 0, 2, 2));
		double a = da + sa - da * sa; int e[3];
		for (int i = 0; i < 3; i++) e[i] = lrint(255 * ((1 - sa) * da * D[i] + (1 - da) * sa * S[i] + sa * da * sep(m, D[i], S[i])));
		if (!is(b, 0, 0, e[0], e[1], e[2], lrint(a * 255), 3)) printf("  blend mode %d\n", m);
		PX(b, 0, 0, e[0], e[1], e[2], lrint(a * 255), 3);
		done(b);
	}
	/* Porter-Duff: R = S*fs + D*fd on premultiplied values. */
	struct { CGBlendMode m; double fs, fd; } pd[] = {
		{kCGBlendModeClear, 0, 0}, {kCGBlendModeCopy, 1, 0}, {kCGBlendModeSourceIn, da, 0}, {kCGBlendModeSourceOut, 1 - da, 0},
		{kCGBlendModeSourceAtop, da, 1 - sa}, {kCGBlendModeDestinationOver, 1 - da, 1}, {kCGBlendModeDestinationIn, 0, sa},
		{kCGBlendModeDestinationOut, 0, 1 - sa}, {kCGBlendModeDestinationAtop, 1 - da, sa}, {kCGBlendModeXOR, 1 - da, 1 - sa},
		{kCGBlendModePlusLighter, 1, 1},
	};
	for (int k = 0; k < 11; k++) {
		Bitmap b = make(2, 2, RGBA);
		CGContextSetRGBFillColor(b.c, D[0], D[1], D[2], da); CGContextFillRect(b.c, CGRectMake(0, 0, 2, 2));
		CGContextSetBlendMode(b.c, pd[k].m);
		CGContextSetRGBFillColor(b.c, S[0], S[1], S[2], sa); CGContextFillRect(b.c, CGRectMake(0, 0, 2, 2));
		int e[4];
		for (int i = 0; i < 4; i++) e[i] = lrint(255 * fmin(1, (i < 3 ? S[i] : 1) * sa * pd[k].fs + (i < 3 ? D[i] : 1) * da * pd[k].fd));
		if (!is(b, 1, 1, e[0], e[1], e[2], e[3], 3)) printf("  Porter-Duff mode %d\n", pd[k].m);
		PX(b, 1, 1, e[0], e[1], e[2], e[3], 3);
		done(b);
	}
}

static void gradients(void) {
	Bitmap b = make(W, H, RGBA);
	CGFloat c[] = {1, 0, 0, 1, 0, 0, 1, 1}, l[] = {0, 1};
	CGGradientRef g = CGGradientCreateWithColorComponents(rgb(), c, l, 2);
	CHECK(g != NULL);
	CGContextDrawLinearGradient(b.c, g, CGPointMake(8, 0), CGPointMake(24, 0), 0);
	PX(b, 4, 10, 0, 0, 0, 0, 0); PX(b, 28, 10, 0, 0, 0, 0, 0);
	for (int x = 9; x < 23; x++) { double t = (x + .5 - 8) / 16; PX(b, x, 10, lrint(255 * (1 - t)), 0, lrint(255 * t), 255, 6); }
	CGContextClearRect(b.c, CGRectMake(0, 0, W, H));
	CGContextDrawLinearGradient(b.c, g, CGPointMake(0, 8), CGPointMake(0, 24), kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation);
	PX(b, 3, 2, 255, 0, 0, 255, 2); PX(b, 3, 30, 0, 0, 255, 255, 2); PX(b, 3, 16, 124, 0, 131, 255, 8);
	CGContextClearRect(b.c, CGRectMake(0, 0, W, H));
	CGContextDrawRadialGradient(b.c, g, CGPointMake(16, 16), 0, CGPointMake(16, 16), 12, 0);
	PX(b, 16, 16, 240, 0, 15, 255, 16); PX(b, 22, 16, 116, 0, 139, 255, 12); PX(b, 30, 16, 0, 0, 0, 0, 0);
	CGGradientRelease(g);
	done(b);
}

static void images(void) {
	unsigned char s[16] = {255, 0, 0, 255, 0, 255, 0, 255, /* bottom row */ 0, 0, 255, 255, 255, 255, 255, 255};
	CGDataProviderRef d = CGDataProviderCreateWithData(NULL, s, 16, NULL);
	CGImageRef i = CGImageCreate(2, 2, 8, 32, 8, rgb(), kCGImageAlphaPremultipliedLast, d, NULL, false, kCGRenderingIntentDefault);
	CHECK(i != NULL); CHECK_EQ(CGImageGetWidth(i), 2);
	Bitmap b = make(W, H, RGBA);
	CGContextSetInterpolationQuality(b.c, kCGInterpolationNone);
	CGContextDrawImage(b.c, CGRectMake(4, 4, 16, 16), i);
	PX(b, 5, 18, 255, 0, 0, 255, 0); PX(b, 18, 18, 0, 255, 0, 255, 0); PX(b, 5, 5, 0, 0, 255, 255, 0); PX(b, 18, 5, 255, 255, 255, 255, 0);
	PX(b, 3, 5, 0, 0, 0, 0, 0); PX(b, 20, 5, 0, 0, 0, 0, 0);
	CGImageRef sub = CGImageCreateWithImageInRect(i, CGRectMake(1, 0, 1, 1));
	CHECK(sub != NULL); CHECK_EQ(CGImageGetWidth(sub), 1);
	CGContextDrawImage(b.c, CGRectMake(24, 24, 4, 4), sub);
	PX(b, 25, 25, 0, 255, 0, 255, 0);
	CGImageRelease(sub);
	CGContextSetAlpha(b.c, 0.5);
	CGContextClearRect(b.c, CGRectMake(0, 0, W, H));
	CGContextDrawImage(b.c, CGRectMake(0, 0, 2, 2), i);
	PX(b, 0, 1, 128, 0, 0, 128, 1);
	CGContextSetAlpha(b.c, 1);
	/* round trip through CGBitmapContextCreateImage is a snapshot */
	CGImageRef snap = CGBitmapContextCreateImage(b.c);
	CGContextClearRect(b.c, CGRectMake(0, 0, W, H));
	CFDataRef data = CGDataProviderCopyData(CGImageGetDataProvider(snap));
	CHECK(data != NULL);
	if (data) { CHECK(CFDataGetLength(data) >= CGImageGetBytesPerRow(snap) * H); CHECK_NEAR(CFDataGetBytePtr(data)[(H - 2) * CGImageGetBytesPerRow(snap)], 128, 1); CFRelease(data); }
	CGImageRelease(snap);
	/* colour key masking */
	CGFloat key[] = {250, 255, 0, 5, 0, 5};
	unsigned char rgbx[16]; memcpy(rgbx, s, 16);
	CGDataProviderRef d2 = CGDataProviderCreateWithData(NULL, rgbx, 16, NULL);
	CGImageRef opaque = CGImageCreate(2, 2, 8, 32, 8, rgb(), kCGImageAlphaNoneSkipLast, d2, NULL, false, kCGRenderingIntentDefault);
	CGImageRef keyed = CGImageCreateWithMaskingColors(opaque, key);
	CHECK(keyed != NULL);
	if (keyed) { CGContextDrawImage(b.c, CGRectMake(0, 0, 2, 2), keyed); PX(b, 0, 1, 0, 0, 0, 0, 0); PX(b, 1, 1, 0, 255, 0, 255, 0); }
	CGImageRelease(keyed); CGImageRelease(opaque); CGDataProviderRelease(d2);
	CGImageRelease(i); CGDataProviderRelease(d);
	done(b);
}

static void transparency_layer(void) {
	Bitmap b = make(W, H, RGBA);
	CGContextSetAlpha(b.c, 0.5);
	CGContextBeginTransparencyLayer(b.c, NULL);
	CGContextSetRGBFillColor(b.c, 1, 0, 0, 1); CGContextFillRect(b.c, CGRectMake(0, 0, 10, 10));
	CGContextSetRGBFillColor(b.c, 0, 0, 1, 1); CGContextFillRect(b.c, CGRectMake(5, 0, 10, 10));
	CGContextEndTransparencyLayer(b.c);
	/* The group is composited once: no red shows through the blue overlap. */
	PX(b, 2, 2, 128, 0, 0, 128, 1); PX(b, 7, 2, 0, 0, 128, 128, 1); PX(b, 12, 2, 0, 0, 128, 128, 1); PX(b, 20, 2, 0, 0, 0, 0, 0);
	done(b);
}

static void shadows(void) {
	Bitmap b = make(W, H, RGBA);
	CGColorRef k = CGColorCreateGenericRGB(0, 0, 0, 1);
	CGContextSetShadowWithColor(b.c, CGSizeMake(6, -6), 0, k);
	CGContextSetRGBFillColor(b.c, 1, 0, 0, 1);
	CGContextFillRect(b.c, CGRectMake(8, 16, 8, 8));
	PX(b, 9, 17, 255, 0, 0, 255, 0); PX(b, 20, 12, 0, 0, 0, 255, 2); PX(b, 10, 12, 0, 0, 0, 0, 0);
	CGContextSetShadowWithColor(b.c, CGSizeZero, 0, NULL);
	CGContextFillRect(b.c, CGRectMake(0, 28, 2, 2));
	PX(b, 5, 25, 0, 0, 0, 0, 0);
	CGColorRelease(k);
	done(b);
}

static void draw_tile(void *info, CGContextRef c) { CGContextSetRGBFillColor(c, 0, 1, 0, 1); CGContextFillRect(c, CGRectMake(0, 0, 2, 2)); }
static void patterns_and_layers(void) {
	Bitmap b = make(W, H, RGBA);
	CGPatternCallbacks cb = {0, draw_tile, NULL};
	CGPatternRef p = CGPatternCreate(NULL, CGRectMake(0, 0, 2, 2), CGAffineTransformIdentity, 4, 4, kCGPatternTilingConstantSpacing, true, &cb);
	CHECK(p != NULL);
	CGColorSpaceRef ps = CGColorSpaceCreatePattern(NULL);
	CGContextSetFillColorSpace(b.c, ps);
	CGFloat one = 1;
	CGContextSetFillPattern(b.c, p, &one);
	CGContextFillRect(b.c, CGRectMake(0, 0, 16, 16));
	PX(b, 0, 0, 0, 255, 0, 255, 1); PX(b, 5, 5, 0, 255, 0, 255, 1); PX(b, 2, 2, 0, 0, 0, 0, 1); PX(b, 9, 6, 0, 0, 0, 0, 1); PX(b, 20, 0, 0, 0, 0, 0, 0);
	CGPatternRelease(p); CGColorSpaceRelease(ps);
	CGLayerRef l = CGLayerCreateWithContext(b.c, CGSizeMake(4, 4), NULL);
	CHECK(l != NULL);
	if (l) {
		CGContextRef lc = CGLayerGetContext(l);
		CGContextSetRGBFillColor(lc, 0, 0, 1, 1); CGContextFillRect(lc, CGRectMake(0, 0, 4, 2));
		CGContextDrawLayerAtPoint(b.c, CGPointMake(20, 20), l);
		PX(b, 21, 21, 0, 0, 255, 255, 0); PX(b, 21, 22, 0, 0, 0, 0, 0);
		CGLayerRelease(l);
	}
	done(b);
}

static void count(void *info, const CGPathElement *e) { ((int *)info)[e->type]++; }
static void paths(void) {
	CGMutablePathRef p = CGPathCreateMutable();
	CHECK(CGPathIsEmpty(p));
	CGPathMoveToPoint(p, NULL, 0, 0); CGPathAddCurveToPoint(p, NULL, 0, 20, 10, 20, 10, 0); CGPathCloseSubpath(p);
	CGRect cb = CGPathGetBoundingBox(p), pb = CGPathGetPathBoundingBox(p);
	CHECK(CGRectEqualToRect(cb, CGRectMake(0, 0, 10, 20)), "%g", cb.size.height);
	CHECK_NEAR(pb.size.height, 15, 1e-6); CHECK_NEAR(pb.size.width, 10, 1e-6);
	CHECK(CGPathContainsPoint(p, NULL, CGPointMake(5, 5), false)); CHECK(!CGPathContainsPoint(p, NULL, CGPointMake(5, 18), false));
	int n[5] = {0}; CGPathApply(p, n, count);
	CHECK_EQ(n[kCGPathElementMoveToPoint], 1); CHECK_EQ(n[kCGPathElementAddCurveToPoint], 1); CHECK_EQ(n[kCGPathElementCloseSubpath], 1);
	CGPathRef copy = CGPathCreateCopy(p); CHECK(CGPathEqualToPath(p, copy)); CGPathRelease(copy);
	CGAffineTransform t = CGAffineTransformMakeScale(2, 2);
	copy = CGPathCreateCopyByTransformingPath(p, &t); CHECK_NEAR(CGPathGetBoundingBox(copy).size.width, 20, 1e-9); CGPathRelease(copy);
	CGPathRelease(p);
	CGPathRef r = CGPathCreateWithRect(CGRectMake(1, 2, 3, 4), NULL); CGRect got;
	CHECK(CGPathIsRect(r, &got) && CGRectEqualToRect(got, CGRectMake(1, 2, 3, 4))); CGPathRelease(r);
	r = CGPathCreateWithEllipseInRect(CGRectMake(0, 0, 10, 10), NULL);
	CHECK(CGPathContainsPoint(r, NULL, CGPointMake(5, 5), true)); CHECK(!CGPathContainsPoint(r, NULL, CGPointMake(1, 1), true)); CGPathRelease(r);
	r = CGPathCreateWithRoundedRect(CGRectMake(0, 0, 10, 10), 4, 4, NULL);
	CHECK(r && !CGPathContainsPoint(r, NULL, CGPointMake(.5, .5), false) && CGPathContainsPoint(r, NULL, CGPointMake(5, .5), false));
	CGPathRef st = r ? CGPathCreateCopyByStrokingPath(r, NULL, 2, kCGLineCapButt, kCGLineJoinMiter, 10) : NULL;
	CHECK(st && CGPathContainsPoint(st, NULL, CGPointMake(5, -.5), false) && !CGPathContainsPoint(st, NULL, CGPointMake(5, 5), false));
	CGPathRelease(st);
	CGFloat dash[] = {2, 2};
	CGMutablePathRef line = CGPathCreateMutable(); CGPathMoveToPoint(line, NULL, 0, 0); CGPathAddLineToPoint(line, NULL, 10, 0);
	CGPathRef dd = CGPathCreateCopyByDashingPath(line, NULL, 0, dash, 2);
	memset(n, 0, sizeof n); if (dd) CGPathApply(dd, n, count);
	CHECK_EQ(n[kCGPathElementMoveToPoint], 3);
	CGPathRelease(dd); CGPathRelease(line); CGPathRelease(r);
	/* A filled circle covers pi r^2. */
	Bitmap b = make(W, H, RGBA); CGContextSetRGBFillColor(b.c, 1, 1, 1, 1);
	CGContextAddArc(b.c, 16, 16, 10, 0, 2 * M_PI, 0); CGContextFillPath(b.c); CGContextFlush(b.c);
	double a = 0; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) a += px(b, x, y)[3] / 255.0;
	CHECK_NEAR(a, M_PI * 100, 3);
	CHECK(CGContextIsPathEmpty(b.c));
	done(b);
}

static void colors(void) {
	CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB); CHECK(srgb != NULL);
	CHECK_EQ(CGColorSpaceGetNumberOfComponents(srgb), 3); CHECK_EQ(CGColorSpaceGetModel(srgb), kCGColorSpaceModelRGB);
	CGFloat c[] = {.1, .2, .3, .4};
	CGColorRef k = CGColorCreate(srgb, c), k2 = CGColorCreateCopyWithAlpha(k, 1), k3 = CGColorCreate(srgb, c);
	CHECK_EQ(CGColorGetNumberOfComponents(k), 4); CHECK_NEAR(CGColorGetAlpha(k), .4, 1e-9); CHECK_NEAR(CGColorGetAlpha(k2), 1, 0); CHECK_NEAR(CGColorGetComponents(k2)[1], .2, 1e-9);
	CHECK(CGColorEqualToColor(k, k3)); CHECK(!CGColorEqualToColor(k, k2)); CHECK(CFEqual(k, k3));
	CHECK(CFGetTypeID(k) == CGColorGetTypeID());
	CGColorRef w = CGColorGetConstantColor(kCGColorWhite); CHECK(w && CGColorGetNumberOfComponents(w) == 2 && CGColorGetComponents(w)[0] == 1);
	CGColorRelease(k); CGColorRelease(k2); CGColorRelease(k3);
	CFStringRef names[] = {kCGColorSpaceDisplayP3, kCGColorSpaceGenericGray, kCGColorSpaceGenericRGBLinear, kCGColorSpaceExtendedSRGB, kCGColorSpaceLinearSRGB, kCGColorSpaceGenericCMYK, kCGColorSpaceGenericGrayGamma2_2, kCGColorSpaceAdobeRGB1998};
	for (int i = 0; i < 8; i++) { CGColorSpaceRef s = CGColorSpaceCreateWithName(names[i]); CHECK(s != NULL, "space %d", i); if (s) { CFStringRef n = CGColorSpaceCopyName(s); CHECK(n && CFEqual(n, names[i]), "name %d", i); if (n) CFRelease(n); CGColorSpaceRelease(s); } }
	CHECK(CGColorSpaceCreateWithName(CFSTR("no such space")) == NULL);
	CGFloat cmyk[] = {0, 1, 1, 0, 1}; CGColorSpaceRef cs = CGColorSpaceCreateDeviceCMYK(); k = CGColorCreate(cs, cmyk);
	Bitmap b = make(2, 2, RGBA); CGContextSetFillColorWithColor(b.c, k); CGContextFillRect(b.c, CGRectMake(0, 0, 2, 2)); PX(b, 0, 0, 255, 0, 0, 255, 40);
	CGColorRelease(k); CGColorSpaceRelease(cs); CGColorSpaceRelease(srgb); done(b);
}

int main(void) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	CASE(formats); CASE(owned_data); CASE(rects); CASE(stroke); CASE(state_and_transform); CASE(clipping); CASE(blend_modes); CASE(gradients);
	CASE(images); CASE(transparency_layer); CASE(shadows); CASE(patterns_and_layers); CASE(paths); CASE(colors);
	return CHECK_DONE();
}
