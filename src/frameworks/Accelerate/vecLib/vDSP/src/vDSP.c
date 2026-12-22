/*
 This file is part of Darling.

 Copyright (C) 2019 Lubos Dolezel

 Darling is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 Darling is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <vDSP/vDSP.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define JOIN_(a, b) a##b
#define JOIN(a, b) JOIN_(a, b)
#define FN(name) JOIN(JOIN(vDSP_, name), SUFFIX)

#define SUFFIX
#define REAL float
#define SPLIT DSPSplitComplex
#define COMPLEX DSPComplex
#define MATH(name) name##f
#define FFT_SETUP FFTSetup
#define FFT_STRUCT OpaqueFFTSetup
#define BIQUAD_SETUP vDSP_biquad_Setup
#define BIQUAD_STRUCT vDSP_biquad_SetupStruct
#define BIQUADM_SETUP vDSP_biquadm_Setup
#define BIQUADM_STRUCT vDSP_biquadm_SetupStruct
#define DFT_SETUP vDSP_DFT_Setup
#define DFT_STRUCT vDSP_DFT_SetupStruct
#include "vDSP_template.h"
#undef SUFFIX
#undef REAL
#undef SPLIT
#undef COMPLEX
#undef MATH
#undef FFT_SETUP
#undef FFT_STRUCT
#undef BIQUAD_SETUP
#undef BIQUAD_STRUCT
#undef BIQUADM_SETUP
#undef BIQUADM_STRUCT
#undef DFT_SETUP
#undef DFT_STRUCT

#define SUFFIX D
#define REAL double
#define SPLIT DSPDoubleSplitComplex
#define COMPLEX DSPDoubleComplex
#define MATH(f) f
#define FFT_SETUP FFTSetupD
#define FFT_STRUCT OpaqueFFTSetupD
#define BIQUAD_SETUP vDSP_biquad_SetupD
#define BIQUAD_STRUCT vDSP_biquad_SetupStructD
#define BIQUADM_SETUP vDSP_biquadm_SetupD
#define BIQUADM_STRUCT vDSP_biquadm_SetupStructD
#define DFT_SETUP vDSP_DFT_SetupD
#define DFT_STRUCT vDSP_DFT_SetupStructD
#include "vDSP_template.h"

#define AT(p, n) p[(vDSP_Stride)(n) * I##p]
#define EACH for (vDSP_Length n = 0; n < N; n++)

/* ---- integers; unsigned arithmetic keeps overflow wrapping, not undefined ---- */

void vDSP_vabsi(const int *A, vDSP_Stride IA, int *C, vDSP_Stride IC, vDSP_Length N)
{ EACH { const int a = AT(A, n); AT(C, n) = a < 0 ? (int)-(unsigned)a : a; } }
void vDSP_vaddi(const int *A, vDSP_Stride IA, const int *B, vDSP_Stride IB, int *C, vDSP_Stride IC, vDSP_Length N)
{ EACH AT(C, n) = (int)((unsigned)AT(A, n) + (unsigned)AT(B, n)); }
void vDSP_vdivi(const int *B, vDSP_Stride IB, const int *A, vDSP_Stride IA, int *C, vDSP_Stride IC, vDSP_Length N)
{ EACH AT(C, n) = AT(A, n) / AT(B, n); }
void vDSP_veqvi(const int *A, vDSP_Stride IA, const int *B, vDSP_Stride IB, int *C, vDSP_Stride IC, vDSP_Length N)
{ EACH AT(C, n) = ~(AT(A, n) ^ AT(B, n)); }
void vDSP_vfilli(const int *A, int *C, vDSP_Stride IC, vDSP_Length N)
{ const int a = *A; EACH AT(C, n) = a; }
void vDSP_vsaddi(const int *A, vDSP_Stride IA, const int *B, int *C, vDSP_Stride IC, vDSP_Length N)
{ const unsigned b = (unsigned)*B; EACH AT(C, n) = (int)((unsigned)AT(A, n) + b); }
void vDSP_vsdivi(const int *A, vDSP_Stride IA, const int *B, int *C, vDSP_Stride IC, vDSP_Length N)
{ const int b = *B; EACH AT(C, n) = AT(A, n) / b; }

/* ---- precision and 24-bit conversion ---- */

void vDSP_vspdp(const float *A, vDSP_Stride IA, double *C, vDSP_Stride IC, vDSP_Length N) { EACH AT(C, n) = AT(A, n); }
void vDSP_vdpsp(const double *A, vDSP_Stride IA, float *C, vDSP_Stride IC, vDSP_Length N) { EACH AT(C, n) = (float)AT(A, n); }

static inline uint32_t get24(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16; }
static inline int32_t sext24(uint32_t v) { return (int32_t)(v ^ 0x800000) - 0x800000; }
static inline void put24(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); }

void vDSP_vflt24(const vDSP_int24 *A, vDSP_Stride IA, float *C, vDSP_Stride IC, vDSP_Length N)
{ EACH AT(C, n) = (float)sext24(get24(AT(A, n).bytes)); }
void vDSP_vfltu24(const vDSP_uint24 *A, vDSP_Stride IA, float *C, vDSP_Stride IC, vDSP_Length N)
{ EACH AT(C, n) = (float)get24(AT(A, n).bytes); }
void vDSP_vfltsm24(const vDSP_int24 *A, vDSP_Stride IA, const float *B, float *C, vDSP_Stride IC, vDSP_Length N)
{ const float b = *B; EACH AT(C, n) = b * (float)sext24(get24(AT(A, n).bytes)); }
void vDSP_vfltsmu24(const vDSP_uint24 *A, vDSP_Stride IA, const float *B, float *C, vDSP_Stride IC, vDSP_Length N)
{ const float b = *B; EACH AT(C, n) = b * (float)get24(AT(A, n).bytes); }
void vDSP_vsmfix24(const float *A, vDSP_Stride IA, const float *B, vDSP_int24 *C, vDSP_Stride IC, vDSP_Length N)
{ const float b = *B; EACH put24(AT(C, n).bytes, (uint32_t)(int32_t)(AT(A, n) * b)); }
void vDSP_vsmfixu24(const float *A, vDSP_Stride IA, const float *B, vDSP_uint24 *C, vDSP_Stride IC, vDSP_Length N)
{ const float b = *B; EACH put24(AT(C, n).bytes, (uint32_t)(AT(A, n) * b)); }

/* ---- fixed point: 1.15 in short, 8.24 in int ---- */

#define FIXED(tag, type, bits) \
void vDSP_dotpr_##tag(const type *A, vDSP_Stride IA, const type *B, vDSP_Stride IB, type *C, vDSP_Length N) \
{ \
	int64_t sum = 0; \
	EACH sum += (int64_t)AT(A, n) * AT(B, n); \
	*C = (type)(sum >> bits); \
} \
void vDSP_dotpr2_##tag(const type *A0, vDSP_Stride IA0, const type *A1, vDSP_Stride IA1, const type *B, vDSP_Stride IB, type *C0, type *C1, vDSP_Length N) \
{ \
	vDSP_dotpr_##tag(A0, IA0, B, IB, C0, N); \
	vDSP_dotpr_##tag(A1, IA1, B, IB, C1, N); \
} \
static void ramp_##tag(const type *I0, const type *I1, vDSP_Stride IS, type *Start, const type *Step, type *O0, type *O1, vDSP_Stride OS, vDSP_Length N, int add) \
{ \
	int64_t gain = *Start; \
	EACH { \
		const vDSP_Stride i = (vDSP_Stride)n * IS, o = (vDSP_Stride)n * OS; \
		const type a = (type)(gain * I0[i] >> bits), b = I1 ? (type)(gain * I1[i] >> bits) : 0; \
		O0[o] = (type)((add ? O0[o] : 0) + a); \
		if (I1) \
			O1[o] = (type)((add ? O1[o] : 0) + b); \
		gain += *Step; \
	} \
	*Start = (type)gain; \
} \
void vDSP_vrampmul_##tag(const type *I, vDSP_Stride IS, type *Start, const type *Step, type *O, vDSP_Stride OS, vDSP_Length N) \
{ ramp_##tag(I, NULL, IS, Start, Step, O, NULL, OS, N, 0); } \
void vDSP_vrampmuladd_##tag(const type *I, vDSP_Stride IS, type *Start, const type *Step, type *O, vDSP_Stride OS, vDSP_Length N) \
{ ramp_##tag(I, NULL, IS, Start, Step, O, NULL, OS, N, 1); } \
void vDSP_vrampmul2_##tag(const type *I0, const type *I1, vDSP_Stride IS, type *Start, const type *Step, type *O0, type *O1, vDSP_Stride OS, vDSP_Length N) \
{ ramp_##tag(I0, I1, IS, Start, Step, O0, O1, OS, N, 0); } \
void vDSP_vrampmuladd2_##tag(const type *I0, const type *I1, vDSP_Stride IS, type *Start, const type *Step, type *O0, type *O1, vDSP_Stride OS, vDSP_Length N) \
{ ramp_##tag(I0, I1, IS, Start, Step, O0, O1, OS, N, 1); }
FIXED(s1_15, short, 15)
FIXED(s8_24, int, 24)

/* ---- setup-free 16 and 32 point transforms ---- */

static vDSP_roots small_roots;
__attribute__((constructor))
static void create_small_roots(void) { if (!vDSP_stage_roots(&small_roots, 32)) abort(); }

static void small_fft(float *Or, float *Oi, const float *Ir, const float *Ii, vDSP_Stride stride, vDSP_Length log2n, FFTDirection direction)
{
	float re[32], im[32];
	const vDSP_Length n = (vDSP_Length)1 << log2n;
	for (vDSP_Length k = 0; k < n; k++) { re[k] = Ir[(vDSP_Stride)k * stride]; im[k] = Ii[(vDSP_Stride)k * stride]; }
	vDSP_fft(&small_roots, re, im, 1, log2n, direction);
	for (vDSP_Length k = 0; k < n; k++) { Or[(vDSP_Stride)k * stride] = re[k]; Oi[(vDSP_Stride)k * stride] = im[k]; }
}
void vDSP_FFT16_copv(float *Output, const float *Input, FFTDirection Direction) { small_fft(Output, Output + 1, Input, Input + 1, 2, 4, Direction); }
void vDSP_FFT32_copv(float *Output, const float *Input, FFTDirection Direction) { small_fft(Output, Output + 1, Input, Input + 1, 2, 5, Direction); }
void vDSP_FFT16_zopv(float *Or, float *Oi, const float *Ir, const float *Ii, FFTDirection Direction) { small_fft(Or, Oi, Ir, Ii, 1, 4, Direction); }
void vDSP_FFT32_zopv(float *Or, float *Oi, const float *Ir, const float *Ii, FFTDirection Direction) { small_fft(Or, Oi, Ir, Ii, 1, 5, Direction); }

/* ---- single-precision-only DFT entry points ---- */

vDSP_DFT_Setup vDSP_DFT_CreateSetup(vDSP_DFT_Setup Previous, vDSP_Length Length) { return vDSP_dft_create(Previous, Length, 3, vDSP_kind_any, 1); }
void vDSP_DFT_zop(const float *Ir, const float *Ii, vDSP_Stride Is, float *Or, float *Oi, vDSP_Stride Os, vDSP_DFT_Direction Direction, vDSP_DFT_Setup Setup)
{
	vDSP_dft_run(Setup, 0, Ir, Ii, Is, Or, Oi, Os, Direction);
}

vDSP_DFT_Setup vDSP_DCT_CreateSetup(vDSP_DFT_Setup Previous, vDSP_Length Length, vDSP_DCT_Type Type)
{
	if (Type < vDSP_DCT_II || Type > vDSP_DCT_IV)
		return NULL;
	return vDSP_dft_create(Previous, Length, 4, vDSP_kind_dct2 + (Type - vDSP_DCT_II), 1);
}
void vDSP_DCT_Execute(const struct vDSP_DFT_SetupStruct *Setup, const float *Input, float *Output)
{
	const vDSP_Length n = Setup->plan->length;
	const float *wr = Setup->plan->shift.re, *wi = Setup->plan->shift.im, *w4 = wi + n;
	/* ponytail: transforms above 2048 points allocate; see vDSP_mixed. */
	float stack[4096], *heap = NULL;
	float *re = 2 * n <= sizeof stack / sizeof *stack ? stack : (heap = malloc(2 * n * sizeof(float)));
	if (!re)
		abort();
	float *im = re + n;
	switch (Setup->kind) {
	case vDSP_kind_dct2:
		memset(im, 0, n * sizeof(float));
		for (vDSP_Length k = 0; k < n / 2; k++) {
			re[k] = Input[2 * k];
			re[n - 1 - k] = Input[2 * k + 1];
		}
		vDSP_dft_run(Setup, 0, re, im, 1, re, im, 1, 1);
		for (vDSP_Length k = 0; k < n; k++)
			Output[k] = re[k] * wr[k] - im[k] * wi[k];
		break;
	case vDSP_kind_dct3:
		re[0] = Input[0] / 2;
		im[0] = 0;
		for (vDSP_Length k = 1; k < n; k++) {
			const float a = Input[k], b = Input[n - k];
			re[k] = (a * wr[k] - b * wi[k]) / 2;
			im[k] = (-a * wi[k] - b * wr[k]) / 2;
		}
		vDSP_dft_run(Setup, 0, re, im, 1, re, im, 1, -1);
		for (vDSP_Length k = 0; k < n / 2; k++) {
			Output[2 * k] = re[k];
			Output[2 * k + 1] = re[n - 1 - k];
		}
		break;
	default:
		for (vDSP_Length k = 0; k < n / 2; k++) {
			const float a = Input[2 * k], b = Input[n - 1 - 2 * k];
			re[k] = a * w4[2 * k] - b * w4[2 * k + 1];
			im[k] = a * w4[2 * k + 1] + b * w4[2 * k];
		}
		vDSP_dft_run(Setup, 1, re, im, 1, re, im, 1, 1);
		for (vDSP_Length k = 0; k < n / 2; k++) {
			Output[2 * k] = re[k] * w4[2 * k] - im[k] * w4[2 * k + 1];
			Output[n - 1 - 2 * k] = -(re[k] * w4[2 * k + 1] + im[k] * w4[2 * k]);
		}
	}
	free(heap);
}

/* ---- multichannel biquad updates ---- */

void vDSP_biquadm_SetCoefficientsDouble(vDSP_biquadm_Setup Setup, const double *Coefficients, vDSP_Length StartSection, vDSP_Length StartChannel, vDSP_Length Sections, vDSP_Length Channels)
{ vDSP_biquadm_set(Setup, Coefficients, NULL, true, StartSection, StartChannel, Sections, Channels); }
void vDSP_biquadm_SetCoefficientsSingle(vDSP_biquadm_Setup Setup, const float *Coefficients, vDSP_Length StartSection, vDSP_Length StartChannel, vDSP_Length Sections, vDSP_Length Channels)
{ vDSP_biquadm_set(Setup, NULL, Coefficients, true, StartSection, StartChannel, Sections, Channels); }

/* Coefficients approach their targets geometrically by Rate per sample and
 * snap once within Threshold. Only the end state is pinned by tests; the
 * transient has not been compared with the original implementation. */
static void set_targets(vDSP_biquadm_Setup s, const double *d, const float *f, float rate, float threshold, vDSP_Length section, vDSP_Length channel, vDSP_Length sections, vDSP_Length channels)
{
	s->rate = rate;
	s->threshold = threshold;
	s->ramping = true;
	vDSP_biquadm_set(s, d, f, false, section, channel, sections, channels);
}
void vDSP_biquadm_SetTargetsDouble(vDSP_biquadm_Setup Setup, const double *Targets, float Rate, float Threshold, vDSP_Length StartSection, vDSP_Length StartChannel, vDSP_Length Sections, vDSP_Length Channels)
{ set_targets(Setup, Targets, NULL, Rate, Threshold, StartSection, StartChannel, Sections, Channels); }
void vDSP_biquadm_SetTargetsSingle(vDSP_biquadm_Setup Setup, const float *Targets, float Rate, float Threshold, vDSP_Length StartSection, vDSP_Length StartChannel, vDSP_Length Sections, vDSP_Length Channels)
{ set_targets(Setup, NULL, Targets, Rate, Threshold, StartSection, StartChannel, Sections, Channels); }
/* One flag per section: an inactive section passes its input through. */
void vDSP_biquadm_SetActiveFilters(vDSP_biquadm_Setup Setup, const bool *FilterStates)
{ memcpy(Setup->active, FilterStates, Setup->sections * sizeof(bool)); }
