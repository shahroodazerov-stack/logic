/* LINK: Accelerate */
#include <complex.h>
static const double complex I_ = I;
#undef I
#include "check.h"
#include <stdbool.h>
#include <stdlib.h>
#include <Accelerate/Accelerate.h>

#define REAL float
#define SPLIT DSPSplitComplex
#define COMPLEX DSPComplex
#define EPS 1.2e-6
#define FN(n) f_##n
#define V(n) n
#define V2(n) n
#include "vdsp_cases.h"
#undef REAL
#undef SPLIT
#undef COMPLEX
#undef EPS
#undef FN
#undef V
#undef V2
#define REAL double
#define SPLIT DSPDoubleSplitComplex
#define COMPLEX DSPDoubleComplex
#define EPS 2e-14
#define FN(n) d_##n
#define V(n) n##D
#define V2(n) n##D
#include "vdsp_cases.h"

static void integers(void)
{
	const int a[4] = {7, -9, 100, -2147483647 - 1}, b[4] = {2, 4, -7, 1}, k = -3; int o[4];
	vDSP_vabsi(a, 1, o, 1, 3); CHECK(o[0] == 7 && o[1] == 9 && o[2] == 100);
	vDSP_vaddi(a, 1, b, 1, o, 1, 3); CHECK(o[0] == 9 && o[1] == -5 && o[2] == 93);
	vDSP_vdivi(b, 1, a, 1, o, 1, 3); CHECK(o[0] == 3 && o[1] == -2 && o[2] == -14);
	vDSP_veqvi(a, 1, b, 1, o, 1, 4); for (int n = 0; n < 4; n++) CHECK_EQ(o[n], ~(a[n] ^ b[n]));
	vDSP_vfilli(&k, o, 1, 4); CHECK(o[0] == -3 && o[3] == -3);
	vDSP_vsaddi(a, 1, &k, o, 1, 3); CHECK(o[0] == 4 && o[1] == -12);
	vDSP_vsdivi(a, 1, &k, o, 1, 3); CHECK(o[0] == -2 && o[1] == 3 && o[2] == -33);
	const float f[3] = {1.5f, -2.25f, 0}; double d[3]; float g[3];
	vDSP_vspdp(f, 1, d, 1, 3); vDSP_vdpsp(d, 1, g, 1, 3); CHECK(d[1] == -2.25 && !memcmp(f, g, sizeof f));
}
static void samples24(void)
{
	const float in[4] = {0.5f, -0.5f, -1, 0}, up = 8388608, down = 1.0f / 8388608; float out[4]; vDSP_int24 s[4]; vDSP_uint24 u[4];
	vDSP_vsmfix24(in, 1, &up, s, 1, 4); const uint8_t want[12] = {0, 0, 0x40, 0, 0, 0xc0, 0, 0, 0x80, 0, 0, 0}; CHECK(!memcmp(s, want, 12), "24-bit samples are packed little-endian");
	vDSP_vfltsm24(s, 1, &down, out, 1, 4); CHECK(!memcmp(in, out, sizeof in)); vDSP_vflt24(s, 1, out, 1, 4); CHECK(out[2] == -8388608);
	vDSP_vfltu24((vDSP_uint24 *)s, 1, out, 1, 4); CHECK(out[1] == 0xc00000);
	const float p[2] = {0.75f, 0.25f}, full = 16777216; vDSP_vsmfixu24(p, 1, &full, u, 1, 2); const float un = 1 / full; vDSP_vfltsmu24(u, 1, &un, out, 1, 2); CHECK(out[0] == 0.75f && out[1] == 0.25f);
}
static void fixed_point(void)
{
	const short h[2] = {16384, 16384}, q[2] = {8192, -4096}; short s, s2; vDSP_dotpr_s1_15(h, 1, q, 1, &s, 2); CHECK_EQ(s, 2048); vDSP_dotpr2_s1_15(h, 1, q, 1, q, 1, &s, &s2, 2); CHECK_EQ(s2, 2560);
	const int one = 1 << 24, v[2] = {one, one / 2}; int r; vDSP_dotpr_s8_24(v, 1, v, 1, &r, 2); CHECK_EQ(r, one + one / 4);
	int start = one, step = -one / 2, out[2]; vDSP_vrampmul_s8_24(v, 1, &start, &step, out, 1, 2); CHECK_EQ(out[0], one); CHECK_EQ(out[1], one / 4); CHECK_EQ(start, 0);
	short g = 16384, gs = 8192, o0[2] = {1, 1}, o1[2] = {1, 1}; vDSP_vrampmuladd2_s1_15(h, q, 1, &g, &gs, o0, o1, 1, 2); CHECK(o0[0] == 8193 && o0[1] == 12289 && o1[0] == 4097 && o1[1] == -3071);
}
static void small_ffts(void)
{
	for (int n = 16; n <= 32; n *= 2) for (int sign = 1; sign >= -1; sign -= 2) {
		float x[64], y[64], re[32], im[32], yr[32], yi[32]; for (int j = 0; j < n; j++) { x[2 * j] = re[j] = sinf(j * 1.1f); x[2 * j + 1] = im[j] = cosf(j * 0.3f); }
		(n == 16 ? vDSP_FFT16_copv : vDSP_FFT32_copv)(y, x, sign); (n == 16 ? vDSP_FFT16_zopv : vDSP_FFT32_zopv)(yr, yi, re, im, sign);
		for (int k = 0; k < n; k++) { double complex t = 0; for (int j = 0; j < n; j++) t += (re[j] + I_ * im[j]) * cexp(-sign * 2 * M_PI * I_ * j * k / n); CHECK_NEAR(y[2 * k], creal(t), 1e-4); CHECK_NEAR(y[2 * k + 1], cimag(t), 1e-4); CHECK(yr[k] == y[2 * k] && yi[k] == y[2 * k + 1]); }
	}
}
static void dct(void)
{
	const int lengths[] = {16, 48, 80, 240};
	for (int l = 0; l < 4; l++) for (int type = 2; type <= 4; type++) {
		int n = lengths[l]; float x[240], y[240]; for (int j = 0; j < n; j++) x[j] = sinf(j * 0.9f) + 0.3f;
		vDSP_DFT_Setup s = vDSP_DCT_CreateSetup(NULL, n, type); CHECK(s != NULL); if (!s) return; vDSP_DCT_Execute(s, x, y);
		for (int k = 0; k < n; k++) { double t = 0; for (int j = 0; j < n; j++) t += type == 2 ? x[j] * cos(M_PI * k * (j + 0.5) / n) : type == 3 ? (j ? x[j] * cos(M_PI * j * (k + 0.5) / n) : x[0] / 2.0) : x[j] * cos(M_PI * (j + 0.5) * (k + 0.5) / n); CHECK_NEAR(y[k], t, 2e-4); }
		vDSP_DFT_DestroySetup(s);
	}
	CHECK(vDSP_DCT_CreateSetup(NULL, 17, vDSP_DCT_II) == NULL);
	float re[16] = {0, 1}, im[16] = {0}, yr[16], yi[16]; vDSP_DFT_Setup s = vDSP_DFT_CreateSetup(NULL, 8); CHECK(s != NULL);
	vDSP_DFT_zop(re, im, 1, yr, yi, 2, vDSP_DFT_FORWARD, s); CHECK_NEAR(yi[4], -1, 1e-6); vDSP_DFT_zop(re, im, 1, yr, yi, 2, vDSP_DFT_INVERSE, s); CHECK_NEAR(yi[4], 1, 1e-6); vDSP_DFT_DestroySetup(s);
}
static void live_filter_updates(void)
{
	const double unit[10] = {1, 0, 0, 0, 0, 3, 0, 0, 0, 0}, half[5] = {0.5, 0, 0, 0, 0}; const float two[5] = {2, 0, 0, 0, 0}; float x[64], y[64]; const float *in[1] = {x}; float *out[1] = {y};
	for (int i = 0; i < 64; i++) x[i] = 1;
	vDSP_biquadm_Setup s = vDSP_biquadm_CreateSetup(unit, 2, 1); const bool off[2] = {true, false}, on[2] = {true, true};
	vDSP_biquadm_SetActiveFilters(s, off); vDSP_biquadm(s, in, 1, out, 1, 4); CHECK(y[3] == 1); vDSP_biquadm_SetActiveFilters(s, on); vDSP_biquadm(s, in, 1, out, 1, 4); CHECK(y[3] == 3);
	vDSP_biquadm_SetCoefficientsDouble(s, half, 0, 0, 1, 1); vDSP_biquadm(s, in, 1, out, 1, 4); CHECK(y[0] == 1.5f); vDSP_biquadm_SetCoefficientsSingle(s, two, 1, 0, 1, 1); vDSP_biquadm(s, in, 1, out, 1, 4); CHECK(y[0] == 1);
	vDSP_biquadm_SetTargetsSingle(s, two, 0.5f, 0.001f, 0, 0, 1, 1); vDSP_biquadm(s, in, 1, out, 1, 64); for (int i = 1; i < 64; i++) CHECK(y[i] >= y[i - 1]); CHECK(y[0] < 4 && y[63] == 4);
	vDSP_biquadm_SetTargetsDouble(s, half, 0.5f, 0.001f, 0, 0, 1, 1); vDSP_biquadm(s, in, 1, out, 1, 64); CHECK(y[63] == 1); vDSP_biquadm_DestroySetup(s);
}

int main(void)
{
	CASE(f_elementwise); CASE(d_elementwise); CASE(f_generators); CASE(d_generators); CASE(f_integration); CASE(d_integration);
	CASE(f_reductions); CASE(d_reductions); CASE(f_filters); CASE(d_filters); CASE(f_matrices); CASE(d_matrices);
	CASE(f_complex_vectors); CASE(d_complex_vectors); CASE(f_conversion); CASE(d_conversion); CASE(f_fft); CASE(d_fft);
	CASE(integers); CASE(samples24); CASE(fixed_point); CASE(small_ffts); CASE(dct); CASE(live_filter_updates);
	return CHECK_DONE();
}
