/* LINK: Accelerate */
/* The original BNNS layer interface: layouts, conversions, activations,
 * batches, rejected descriptors and memory ownership. */
#include "check.h"
#include <stdlib.h>
#include <Accelerate/Accelerate.h>

#define FLOATS(p) { .data = (p), .data_type = BNNSDataTypeFloat32 }
static void activations(void)
{
	static const struct { BNNSActivationFunction f; float a, b, want[4]; } t[] = {
		{BNNSActivationFunctionIdentity, 0, 0, {-2, 0, 0.5f, 7}}, {BNNSActivationFunctionRectifiedLinear, 0, 0, {0, 0, 0.5f, 7}}, {BNNSActivationFunctionLeakyRectifiedLinear, 0.25f, 0, {-0.5f, 0, 0.5f, 7}},
		{BNNSActivationFunctionSigmoid, 0, 0, {0.11920292f, 0.5f, 0.62245933f, 0.99908895f}}, {BNNSActivationFunctionTanh, 0, 0, {-0.96402758f, 0, 0.46211716f, 0.99999834f}}, {BNNSActivationFunctionScaledTanh, 2, 0.5f, {-1.5231883f, 0, 0.48983732f, 1.9963559f}},
		{BNNSActivationFunctionAbs, 0, 0, {2, 0, 0.5f, 7}}, {BNNSActivationFunctionLinear, 0.2f, 0, {-0.4f, 0, 0.1f, 1.4f}}, {BNNSActivationFunctionClamp, -1, 5, {-1, 0, 0.5f, 5}} };
	const float x[4] = {-2, 0, 0.5f, 7}; const BNNSVectorDescriptor d = { 4, BNNSDataTypeFloat32 };
	for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
		const BNNSActivation a = { .function = t[i].f, .alpha = t[i].a, .beta = t[i].b }; float y[4]; BNNSFilter f = BNNSFilterCreateVectorActivationLayer(&d, &d, &a, NULL);
		CHECK(f != NULL); CHECK_EQ(BNNSFilterApply(f, x, y), 0); for (int j = 0; j < 4; j++) CHECK_NEAR(y[j], t[i].want[j], 1e-6); BNNSFilterDestroy(f);
	}
	/* The example values from the softmax documentation. */
	const float in[7] = {3, 5, 1, 6, 2, 1, 4}, want[7] = {0.031415492f, 0.23213086f, 0.004251625f, 0.63099706f, 0.011557114f, 0.004251625f, 0.08539616f}; float y[7];
	const BNNSVectorDescriptor seven = { 7, BNNSDataTypeFloat32 }; const BNNSActivation soft = { .function = BNNSActivationFunctionSoftmax }; BNNSFilter f = BNNSFilterCreateVectorActivationLayer(&seven, &seven, &soft, NULL);
	CHECK_EQ(BNNSFilterApply(f, in, y), 0); for (int j = 0; j < 7; j++) CHECK_NEAR(y[j], want[j], 1e-6); BNNSFilterDestroy(f);
}

static void integers(void)
{
	/* Y = scale * X + bias on input; X = saturate(Y / scale - bias) on output. */
	const BNNSVectorDescriptor i8 = { 4, BNNSDataTypeInt8, 0.5f, 1 }, f32 = { 4, BNNSDataTypeFloat32 }, u8 = { 4, BNNSDataTypeUInt8, 2, 3 }, half = { 4, BNNSDataTypeFloat16 }; const BNNSActivation id = {0};
	const signed char x[4] = {-128, 0, 5, 127}; float y[4]; BNNSFilter f = BNNSFilterCreateVectorActivationLayer(&i8, &f32, &id, NULL); CHECK_EQ(BNNSFilterApply(f, x, y), 0); CHECK(y[0] == -63 && y[1] == 1 && y[2] == 3.5f && y[3] == 64.5f); BNNSFilterDestroy(f);
	const float big[4] = {-100, 6, 26, 5000}; unsigned char b[4]; f = BNNSFilterCreateVectorActivationLayer(&f32, &u8, &id, NULL); CHECK_EQ(BNNSFilterApply(f, big, b), 0); CHECK(b[0] == 0 && b[1] == 0 && b[2] == 10 && b[3] == 255); BNNSFilterDestroy(f);
	const float r[4] = {1, -2.5f, 1e6f, 0x1p-24f}; unsigned short h[4]; f = BNNSFilterCreateVectorActivationLayer(&f32, &half, &id, NULL); CHECK_EQ(BNNSFilterApply(f, r, h), 0); CHECK(h[0] == 0x3c00 && h[1] == 0xc100 && h[2] == 0x7c00 && h[3] == 1); BNNSFilterDestroy(f);
	f = BNNSFilterCreateVectorActivationLayer(&half, &f32, &id, NULL); CHECK_EQ(BNNSFilterApply(f, h, y), 0); CHECK(y[0] == 1 && y[1] == -2.5f && isinf(y[2]) && y[3] == 0x1p-24f); BNNSFilterDestroy(f);
	const BNNSActivation shift = { .function = BNNSActivationFunctionIntegerLinearSaturate, .iscale = 3, .ioffset = -1, .ishift = 1 }; const BNNSVectorDescriptor i32 = { 4, BNNSDataTypeInt32, 1, 0 }, out8 = { 4, BNNSDataTypeInt8, 1, 0 };
	const int w[4] = {-3, 4, 1000, 0}; signed char s[4]; f = BNNSFilterCreateVectorActivationLayer(&i32, &out8, &shift, NULL); CHECK_EQ(BNNSFilterApply(f, w, s), 0); CHECK(s[0] == -5 && s[1] == 5 && s[2] == 127 && s[3] == -1); BNNSFilterDestroy(f);
}

static void fully_connected(void)
{
	float w[6] = {1, 2, 3, 4, 5, 6}, b[2] = {10, -100}; const float x[6] = {1, 0, -1, 2, 2, 2}; float y[4]; const BNNSVectorDescriptor in = { 3, BNNSDataTypeFloat32 }, out = { 2, BNNSDataTypeFloat32 };
	const BNNSFullyConnectedLayerParameters p = { 3, 2, FLOATS(w), FLOATS(b), {0} }; BNNSFilter f = BNNSFilterCreateFullyConnectedLayer(&in, &out, &p, NULL);
	const BNNSFilterParameters client = { .flags = BNNSFlagsUseClientPtr }; BNNSFilter g = BNNSFilterCreateFullyConnectedLayer(&in, &out, &p, &client);
	w[0] = 1000; /* copied by f, shared with g */
	CHECK_EQ(BNNSFilterApplyBatch(f, 2, x, 3, y, 2), 0); CHECK(y[0] == 8 && y[1] == -102 && y[2] == 22 && y[3] == -70); CHECK_EQ(BNNSFilterApply(g, x, y), 0); CHECK(y[0] == 1007);
	BNNSFilterDestroy(f); BNNSFilterDestroy(g);
	const unsigned char index[6] = {0, 1, 2, 3, 4, 5}; float table[256]; for (int i = 0; i < 256; i++) table[i] = i + 1;
	BNNSFullyConnectedLayerParameters q = p; q.weights = (BNNSLayerData){ index, BNNSDataTypeIndexed8, 0, 0, table }; q.bias = (BNNSLayerData){0}; f = BNNSFilterCreateFullyConnectedLayer(&in, &out, &q, NULL); CHECK_EQ(BNNSFilterApply(f, x, y), 0); CHECK(y[0] == -2 && y[1] == -2); BNNSFilterDestroy(f);
	q.weights.data_table = NULL; CHECK(!BNNSFilterCreateFullyConnectedLayer(&in, &out, &q, NULL)); q = p; q.in_size = 4; CHECK(!BNNSFilterCreateFullyConnectedLayer(&in, &out, &q, NULL)); q = p; q.weights.data = NULL; CHECK(!BNNSFilterCreateFullyConnectedLayer(&in, &out, &q, NULL));
}

enum { W = 5, H = 4, IN = 2, OUT = 3, KW = 3, KH = 2, ROW = 7, IMAGE = 40 };
static void images(void)
{
	float x[IMAGE * IN], w[OUT * IN * KH * KW], bias[OUT] = {1, 2, 3}, y[90];
	for (int i = 0; i < IMAGE * IN; i++) x[i] = i * 37 % 19 - 9; for (int i = 0; i < OUT * IN * KH * KW; i++) w[i] = i * 13 % 7 - 3;
	const int ow = (W + 2 - KW) / 2 + 1, oh = H + 2 - KH + 1; const BNNSImageStackDescriptor in = { W, H, IN, ROW, IMAGE, BNNSDataTypeFloat32 }, out = { ow, oh, OUT, ow + 1, (ow + 1) * oh, BNNSDataTypeFloat32 };
	const BNNSConvolutionLayerParameters p = { 2, 1, 1, 1, KW, KH, IN, OUT, FLOATS(w), FLOATS(bias), {0} }; BNNSFilter f = BNNSFilterCreateConvolutionLayer(&in, &out, &p, NULL); CHECK(f != NULL);
	for (int i = 0; i < 90; i++) y[i] = -777; CHECK_EQ(BNNSFilterApply(f, x, y), 0);
	for (int o = 0; o < OUT; o++) for (int r = 0; r < oh; r++) { for (int c = 0; c < ow; c++) {
		float s = bias[o]; for (int i = 0; i < IN; i++) for (int ky = 0; ky < KH; ky++) for (int kx = 0; kx < KW; kx++) { const int px = c * 2 + kx - 1, py = r + ky - 1; if (px >= 0 && py >= 0 && px < W && py < H) s += x[i * IMAGE + py * ROW + px] * w[((o * IN + i) * KH + ky) * KW + kx]; }
		CHECK_NEAR(y[(o * oh + r) * (ow + 1) + c], s, 1e-4); } CHECK(y[(o * oh + r) * (ow + 1) + ow] == -777, "row padding was written"); }
	BNNSFilterDestroy(f);
	const BNNSImageStackDescriptor pooled = { 2, 2, IN, 2, 4, BNNSDataTypeFloat32 };
	for (int average = 0; average < 2; average++) {
		const BNNSPoolingLayerParameters q = { 3, 2, 0, 0, 2, 2, IN, IN, average ? BNNSPoolingFunctionAverage : BNNSPoolingFunctionMax, {0}, {0} }; f = BNNSFilterCreatePoolingLayer(&in, &pooled, &q, NULL); CHECK(f != NULL); CHECK_EQ(BNNSFilterApply(f, x, y), 0);
		for (int c = 0; c < IN; c++) for (int r = 0; r < 2; r++) for (int k = 0; k < 2; k++) { const float *s = x + c * IMAGE + r * 2 * ROW + k * 3; CHECK_NEAR(y[c * 4 + r * 2 + k], average ? (s[0] + s[1] + s[ROW] + s[ROW + 1]) / 4 : fmaxf(fmaxf(s[0], s[1]), fmaxf(s[ROW], s[ROW + 1])), 1e-6); }
		BNNSFilterDestroy(f);
	}
	BNNSImageStackDescriptor bad = out; bad.width++; CHECK(!BNNSFilterCreateConvolutionLayer(&in, &bad, &p, NULL)); bad = in; bad.row_stride = W - 1; CHECK(!BNNSFilterCreateConvolutionLayer(&bad, &out, &p, NULL)); bad = in; bad.data_type = (BNNSDataType)0x1234; CHECK(!BNNSFilterCreateConvolutionLayer(&bad, &out, &p, NULL));
	BNNSConvolutionLayerParameters zero = p; zero.x_stride = 0; CHECK(!BNNSFilterCreateConvolutionLayer(&in, &out, &zero, NULL));
}

static int live, fail_after = -1;
static int my_alloc(void **p, size_t align, size_t size) { if (fail_after == 0) return 12; if (fail_after > 0) fail_after--; live++; return posix_memalign(p, align, size); }
static void my_free(void *p) { live--; free(p); }
static void ownership(void)
{
	float w[4] = {1, 2, 3, 4}, b[2] = {0, 0}, x[2] = {1, 1}, y[2]; const BNNSVectorDescriptor d = { 2, BNNSDataTypeFloat32 }; const BNNSFullyConnectedLayerParameters p = { 2, 2, FLOATS(w), FLOATS(b), {0} }; const BNNSFilterParameters mine = { 0, 1, my_alloc, my_free };
	for (int i = 0; i < 100; i++) { BNNSFilter f = BNNSFilterCreateFullyConnectedLayer(&d, &d, &p, &mine); const int held = live; CHECK_EQ(BNNSFilterApply(f, x, y), 0); CHECK(live == held && y[1] == 7); BNNSFilterDestroy(f); }
	CHECK_EQ(live, 0); for (int i = 0; i < 4; i++) { fail_after = i; CHECK(!BNNSFilterCreateFullyConnectedLayer(&d, &d, &p, &mine)); CHECK_EQ(live, 0); }
	CHECK_EQ(BNNSFilterApply(NULL, x, y), -1); BNNSFilterDestroy(NULL);
}
int main(void) { CASE(activations); CASE(integers); CASE(fully_connected); CASE(images); CASE(ownership); return CHECK_DONE(); }
