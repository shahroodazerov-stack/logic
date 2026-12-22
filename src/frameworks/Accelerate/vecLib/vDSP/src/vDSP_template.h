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

/*
 * Precision-independent vDSP kernels. vDSP.c includes this file once with
 * REAL=float and once with REAL=double. Behaviour follows the operations
 * published in Apple's vDSP reference: strides count REAL elements, setups are
 * immutable while executing, and nothing here allocates unless noted.
 */

#define A_(n) A[(vDSP_Stride)(n) * IA]
#define B_(n) B[(vDSP_Stride)(n) * IB]
#define C_(n) C[(vDSP_Stride)(n) * IC]
#define D_(n) D[(vDSP_Stride)(n) * ID]
#define E_(n) E[(vDSP_Stride)(n) * IE]
#define V(n) const REAL *n, vDSP_Stride I##n
#define W(n) REAL *n, vDSP_Stride I##n
#define Z(n) const SPLIT *n, vDSP_Stride I##n
#define LOOP for (vDSP_Length n = 0; n < N; n++)
/* Reductions may be re-ordered; this is what lets them vectorize. */
#define REASSOCIATE _Pragma("clang fp reassociate(on)")
#define RE(z, n) z->realp[(vDSP_Stride)(n) * I##z]
#define IM(z, n) z->imagp[(vDSP_Stride)(n) * I##z]

/* ---- elementwise, real ---- */

#define MAP1(name, expr) \
void FN(name)(V(A), W(C), vDSP_Length N) { LOOP { const REAL a = A_(n); C_(n) = (expr); } }
MAP1(vabs, MATH(fabs)(a))
MAP1(vneg, -a)
MAP1(vnabs, -MATH(fabs)(a))
MAP1(vsq, a * a)
MAP1(vssq, a * MATH(fabs)(a))
MAP1(vfrac, a - MATH(trunc)(a))

#define MAP2(name, P1, P2, expr) \
void FN(name)(V(P1), V(P2), W(C), vDSP_Length N) \
{ LOOP { const REAL a = A_(n), b = B_(n); C_(n) = (expr); } }
MAP2(vadd, A, B, a + b)
MAP2(vsub, B, A, a - b)
MAP2(vmul, A, B, a * b)
MAP2(vdiv, B, A, a / b)
MAP2(vmax, A, B, a > b ? a : b)
MAP2(vmin, A, B, a < b ? a : b)
MAP2(vmaxmg, A, B, MATH(fmax)(MATH(fabs)(a), MATH(fabs)(b)))
MAP2(vminmg, A, B, MATH(fmin)(MATH(fabs)(a), MATH(fabs)(b)))
MAP2(vdist, A, B, MATH(sqrt)(a * a + b * b))

#define MAP3(name, expr) \
void FN(name)(V(A), V(B), V(C), W(D), vDSP_Length N) \
{ LOOP { const REAL a = A_(n), b = B_(n), c = C_(n); D_(n) = (expr); } }
MAP3(vam, (a + b) * c)
MAP3(vsbm, (a - b) * c)
MAP3(vma, a * b + c)
MAP3(vmsb, a * b - c)
MAP3(venvlp, (c > a || c < b) ? c : 0)

#define MAP4(name, expr) \
void FN(name)(V(A), V(B), V(C), V(D), W(E), vDSP_Length N) \
{ LOOP { const REAL a = A_(n), b = B_(n), c = C_(n), d = D_(n); E_(n) = (expr); } }
MAP4(vaam, (a + b) * (c + d))
MAP4(vsbsbm, (a - b) * (c - d))
MAP4(vasbm, (a + b) * (c - d))
MAP4(vmma, a * b + c * d)
MAP4(vmmsb, a * b - c * d)
MAP4(vpythg, MATH(sqrt)((a - c) * (a - c) + (b - d) * (b - d)))

#define MAPVVS(name, expr) \
void FN(name)(V(A), V(B), const REAL *C, W(D), vDSP_Length N) \
{ const REAL c = *C; LOOP { const REAL a = A_(n), b = B_(n); D_(n) = (expr); } }
MAPVVS(vasm, (a + b) * c)
MAPVVS(vsbsm, (a - b) * c)
MAPVVS(vmsa, a * b + c)
MAPVVS(vintb, a + c * (b - a))

#define MAPVSV(name, expr) \
void FN(name)(V(A), const REAL *B, V(C), W(D), vDSP_Length N) \
{ const REAL b = *B; LOOP { const REAL a = A_(n), c = C_(n); D_(n) = (expr); } }
MAPVSV(vsma, a * b + c)
MAPVSV(vsmsb, a * b - c)

#define MAPVSS(name, expr) \
void FN(name)(V(A), const REAL *B, const REAL *C, W(D), vDSP_Length N) \
{ const REAL b = *B, c = *C; LOOP { const REAL a = A_(n); D_(n) = (expr); } }
MAPVSS(vsmsa, a * b + c)
MAPVSS(vclip, a < b ? b : (a > c ? c : a))
MAPVSS(viclip, (a <= b || a >= c) ? a : (a < 0 ? b : c))
MAPVSS(vlim, a >= b ? c : -c)
MAPVSS(vthrsc, a >= b ? c : -c)

#define MAPVS(name, expr) \
void FN(name)(V(A), const REAL *B, W(C), vDSP_Length N) \
{ const REAL b = *B; LOOP { const REAL a = A_(n); C_(n) = (expr); } }
MAPVS(vsadd, a + b)
MAPVS(vsmul, a * b)
MAPVS(vsdiv, a / b)
MAPVS(vthr, a >= b ? a : b)
MAPVS(vthres, a >= b ? a : 0)
/* Running linear average: C already represents the mean of B vectors. */
MAPVS(vavlin, (C_(n) * b + a) / (b + 1))

void FN(svdiv)(const REAL *A, V(B), W(C), vDSP_Length N) { const REAL a = *A; LOOP C_(n) = a / B_(n); }

void FN(vsmsma)(V(A), const REAL *B, V(C), const REAL *D, W(E), vDSP_Length N)
{
	const REAL b = *B, d = *D;
	LOOP E_(n) = A_(n) * b + C_(n) * d;
}

void FN(vaddsub)(const REAL *I0, vDSP_Stride II0, const REAL *I1, vDSP_Stride II1,
	REAL *O0, vDSP_Stride IO0, REAL *O1, vDSP_Stride IO1, vDSP_Length N)
{
	LOOP {
		const REAL a = I0[(vDSP_Stride)n * II0], b = I1[(vDSP_Stride)n * II1];
		O0[(vDSP_Stride)n * IO0] = b + a;
		O1[(vDSP_Stride)n * IO1] = b - a;
	}
}

void FN(vclipc)(V(A), const REAL *B, const REAL *C, W(D), vDSP_Length N, vDSP_Length *NLow, vDSP_Length *NHigh)
{
	const REAL b = *B, c = *C;
	vDSP_Length low = 0, high = 0;
	LOOP {
		const REAL a = A_(n);
		low += a < b;
		high += a > c;
		D_(n) = a < b ? b : (a > c ? c : a);
	}
	*NLow = low;
	*NHigh = high;
}

void FN(vdbcon)(V(A), const REAL *B, W(C), vDSP_Length N, unsigned int F)
{
	const REAL scale = F ? 20 : 10, b = *B;
	LOOP C_(n) = scale * MATH(log10)(A_(n) / b);
}

/* ---- generation, movement, lookup ---- */

void FN(vclr)(W(C), vDSP_Length N) { LOOP C_(n) = 0; }
void FN(vfill)(const REAL *A, W(C), vDSP_Length N) { const REAL a = *A; LOOP C_(n) = a; }
void FN(vramp)(const REAL *A, const REAL *B, W(C), vDSP_Length N)
{
	const REAL a = *A, b = *B;
	LOOP C_(n) = a + (REAL)n * b;
}
void FN(vgen)(const REAL *A, const REAL *B, W(C), vDSP_Length N)
{
	const REAL a = *A, b = *B, step = N > 1 ? (b - a) / (REAL)(N - 1) : 0;
	LOOP C_(n) = a + (REAL)n * step;
	if (N > 1)
		C_(N - 1) = b;
}
void FN(vtmerg)(V(A), V(B), W(C), vDSP_Length N)
{
	const REAL scale = N > 1 ? 1 / (REAL)(N - 1) : 0;
	LOOP C_(n) = A_(n) + (B_(n) - A_(n)) * ((REAL)n * scale);
}
void FN(vrvrs)(W(C), vDSP_Length N)
{
	for (vDSP_Length n = 0; n < N / 2; n++) {
		const REAL t = C_(n);
		C_(n) = C_(N - 1 - n);
		C_(N - 1 - n) = t;
	}
}
void FN(vswap)(W(A), W(B), vDSP_Length N) { LOOP { const REAL t = A_(n); A_(n) = B_(n); B_(n) = t; } }
void FN(vcmprs)(V(A), V(B), W(C), vDSP_Length N)
{
	vDSP_Length out = 0;
	LOOP if (B_(n) != 0) { C_(out) = A_(n); out++; }
}
void FN(vindex)(const REAL *A, V(B), W(C), vDSP_Length N) { LOOP C_(n) = A[(vDSP_Length)B_(n)]; }
void FN(vgathr)(const REAL *A, const vDSP_Length *B, vDSP_Stride IB, W(C), vDSP_Length N)
{
	LOOP C_(n) = A[B_(n) - 1]; /* one-based indices are part of the contract */
}
void FN(vgathra)(const REAL **A, vDSP_Stride IA, W(C), vDSP_Length N) { LOOP C_(n) = *A_(n); }

void FN(vgenp)(V(A), V(B), W(C), vDSP_Length N, vDSP_Length M)
{
	if (!M)
		return;
	vDSP_Length m = 0;
	LOOP {
		const REAL x = (REAL)n;
		while (m + 1 < M && x > B_(m + 1))
			m++;
		if (x <= B_(0))
			C_(n) = A_(0);
		else if (m + 1 >= M || x >= B_(M - 1))
			C_(n) = A_(M - 1);
		else
			C_(n) = A_(m) + (A_(m + 1) - A_(m)) * (x - B_(m)) / (B_(m + 1) - B_(m));
	}
}
/* The final sample is addressed without touching A[M], which need not exist. */
void FN(vlint)(const REAL *A, V(B), W(C), vDSP_Length N, vDSP_Length M)
{
	LOOP {
		const REAL position = B_(n);
		const vDSP_Length i = (vDSP_Length)position;
		const REAL t = position - (REAL)i;
		C_(n) = (t == 0 || i + 1 >= M) ? A[i] : A[i] + t * (A[i + 1] - A[i]);
	}
}
void FN(vqint)(const REAL *A, V(B), W(C), vDSP_Length N, vDSP_Length M)
{
	LOOP {
		const REAL position = B_(n);
		vDSP_Length i = (vDSP_Length)position;
		if (i + 2 > M)
			i = M - 2;
		if (i < 1)
			i = 1;
		const REAL t = position - (REAL)i;
		C_(n) = (A[i - 1] * (t * t - t) + A[i] * (2 - 2 * t * t) + A[i + 1] * (t * t + t)) / 2;
	}
}
void FN(vpoly)(V(A), V(B), W(C), vDSP_Length N, vDSP_Length P)
{
	LOOP {
		const REAL x = B_(n);
		REAL y = A_(0);
		for (vDSP_Length p = 1; p <= P; p++)
			y = y * x + A_(p);
		C_(n) = y;
	}
}
void FN(vtabi)(V(A), const REAL *S1, const REAL *S2, const REAL *C, vDSP_Length M, W(D), vDSP_Length N)
{
	LOOP {
		const REAL p = A_(n) * *S1 + *S2;
		if (!(p >= 0))
			D_(n) = C[0];
		else if (p < (REAL)(M - 1)) {
			const vDSP_Length q = (vDSP_Length)p;
			const REAL r = p - (REAL)q;
			D_(n) = (1 - r) * C[q] + r * C[q + 1];
		} else
			D_(n) = C[M - 1];
	}
}

static int FN(cmp)(const void *a, const void *b)
{
	const REAL x = *(const REAL *)a, y = *(const REAL *)b;
	return (x > y) - (x < y);
}
void FN(vsort)(REAL *C, vDSP_Length N, int Order)
{
	qsort(C, N, sizeof *C, FN(cmp));
	if (Order < 0)
		FN(vrvrs)(C, 1, N);
}
static void FN(sift)(const REAL *C, vDSP_Length *I, vDSP_Length root, vDSP_Length end, int descending)
{
	for (vDSP_Length child; (child = 2 * root + 1) < end; root = child) {
		if (child + 1 < end && (descending ? C[I[child + 1]] < C[I[child]] : C[I[child + 1]] > C[I[child]]))
			child++;
		if (descending ? C[I[root]] <= C[I[child]] : C[I[root]] >= C[I[child]])
			return;
		const vDSP_Length t = I[root];
		I[root] = I[child];
		I[child] = t;
	}
}
/* Permutes the caller's index vector so that C[I[n]] is ordered. */
void FN(vsorti)(const REAL *C, vDSP_Length *I, vDSP_Length *Temporary, vDSP_Length N, int Order)
{
	(void)Temporary;
	for (vDSP_Length i = N / 2; i-- > 0;)
		FN(sift)(C, I, i, N, Order < 0);
	for (vDSP_Length end = N; end > 1;) {
		const vDSP_Length t = I[0];
		I[0] = I[--end];
		I[end] = t;
		FN(sift)(C, I, 0, end, Order < 0);
	}
}

/* ---- ramps: *Start advances so consecutive buffers join without a step ---- */

#define RAMP(name, op) \
void FN(name)(const REAL *I, vDSP_Stride IS, REAL *Start, const REAL *Step, REAL *O, vDSP_Stride OS, vDSP_Length N) \
{ \
	const REAL start = *Start, step = *Step; \
	LOOP O[(vDSP_Stride)n * OS] op (start + (REAL)n * step) * I[(vDSP_Stride)n * IS]; \
	*Start = start + (REAL)N * step; \
} \
void FN(name##2)(const REAL *I0, const REAL *I1, vDSP_Stride IS, REAL *Start, const REAL *Step, \
	REAL *O0, REAL *O1, vDSP_Stride OS, vDSP_Length N) \
{ \
	const REAL start = *Start, step = *Step; \
	LOOP { \
		const REAL gain = start + (REAL)n * step; \
		const REAL a = I0[(vDSP_Stride)n * IS], b = I1[(vDSP_Stride)n * IS]; \
		O0[(vDSP_Stride)n * OS] op gain * a; \
		O1[(vDSP_Stride)n * OS] op gain * b; \
	} \
	*Start = start + (REAL)N * step; \
}
RAMP(vrampmul, =)
RAMP(vrampmuladd, +=)

/* ---- integration and sliding windows (safe when C aliases A) ---- */

void FN(vrsum)(V(A), const REAL *S, W(C), vDSP_Length N)
{
	const REAL s = *S;
	REAL sum = 0;
	LOOP {
		if (n)
			sum += A_(n) * s;
		C_(n) = sum;
	}
}
void FN(vtrapz)(V(A), const REAL *B, W(C), vDSP_Length N)
{
	const REAL h = *B / 2;
	REAL sum = 0, previous = 0;
	LOOP {
		const REAL a = A_(n);
		if (n)
			sum += (previous + a) * h;
		previous = a;
		C_(n) = sum;
	}
}
void FN(vsimps)(V(A), const REAL *B, W(C), vDSP_Length N)
{
	const REAL h = *B;
	REAL a1 = 0, a2 = 0, c1 = 0, c2 = 0;
	LOOP {
		const REAL a = A_(n);
		const REAL c = n == 0 ? 0 : n == 1 ? (a1 + a) * h / 2 : c2 + (a2 + 4 * a1 + a) * h / 3;
		a2 = a1; a1 = a;
		c2 = c1; c1 = c;
		C_(n) = c;
	}
}
/* ponytail: O(N*P), no drift or NaN carry-over; use a deque if P ever gets large. */
void FN(vswsum)(V(A), W(C), vDSP_Length N, vDSP_Length P)
{
	REASSOCIATE
	LOOP {
		REAL sum = 0;
		for (vDSP_Length p = 0; p < P; p++)
			sum += A_(n + p);
		C_(n) = sum;
	}
}
void FN(vswmax)(V(A), W(C), vDSP_Length N, vDSP_Length P)
{
	LOOP {
		REAL m = A_(n);
		for (vDSP_Length p = 1; p < P; p++)
			m = A_(n + p) > m ? A_(n + p) : m;
		C_(n) = m;
	}
}

/* ---- reductions ---- */

#define SUM(name, term, finish) \
void FN(name)(V(A), REAL *C, vDSP_Length N) \
{ \
	REASSOCIATE \
	REAL sum = 0; \
	LOOP { const REAL a = A_(n); sum += (term); } \
	*C = (finish); \
}
SUM(sve, a, sum)
SUM(svesq, a * a, sum)
SUM(svemg, MATH(fabs)(a), sum)
SUM(svs, a * MATH(fabs)(a), sum)
SUM(meanv, a, sum / (REAL)N)
SUM(meamgv, MATH(fabs)(a), sum / (REAL)N)
SUM(measqv, a * a, sum / (REAL)N)
SUM(mvessq, a * MATH(fabs)(a), sum / (REAL)N)
SUM(rmsqv, a * a, MATH(sqrt)(sum / (REAL)N))

void FN(sve_svesq)(V(A), REAL *Sum, REAL *SumOfSquares, vDSP_Length N)
{
	REASSOCIATE
	REAL sum = 0, squares = 0;
	LOOP { const REAL a = A_(n); sum += a; squares += a * a; }
	*Sum = sum;
	*SumOfSquares = squares;
}

#define EXTREME(name, start, value, op) \
void FN(name)(V(A), REAL *C, vDSP_Length N) \
{ \
	REAL m = (start); \
	LOOP { const REAL a = (value); m = a op m ? a : m; } \
	*C = m; \
} \
void FN(name##i)(V(A), REAL *C, vDSP_Length *I, vDSP_Length N) \
{ \
	REAL m = (start); \
	vDSP_Length index = 0; \
	LOOP { const REAL a = (value); if (a op m) { m = a; index = n; } } \
	*C = m; \
	*I = index * (vDSP_Length)IA; \
}
EXTREME(maxv, -INFINITY, A_(n), >)
EXTREME(maxmgv, 0, MATH(fabs)(A_(n)), >)
EXTREME(minv, INFINITY, A_(n), <)
EXTREME(minmgv, INFINITY, MATH(fabs)(A_(n)), <)

void FN(nzcros)(V(A), vDSP_Length B, vDSP_Length *C, vDSP_Length *D, vDSP_Length N)
{
	vDSP_Length count = 0, last = 0;
	for (vDSP_Length n = 1; n < N && count < B; n++)
		if (!signbit(A_(n - 1)) != !signbit(A_(n)) && ++count == B)
			last = n * (vDSP_Length)IA;
	*C = last;
	*D = count;
}

void FN(normalize)(V(A), W(C), REAL *Mean, REAL *StandardDeviation, vDSP_Length N)
{
	REASSOCIATE
	REAL mean, squares = 0;
	FN(meanv)(A, IA, &mean, N);
	LOOP { const REAL d = A_(n) - mean; squares += d * d; }
	const REAL deviation = MATH(sqrt)(squares / (REAL)N);
	*Mean = mean;
	*StandardDeviation = deviation;
	if (C)
		LOOP C_(n) = (A_(n) - mean) / deviation;
}

void FN(dotpr)(V(A), V(B), REAL *C, vDSP_Length N)
{
	REASSOCIATE
	REAL sum = 0;
	if (IA == 1 && IB == 1)
		LOOP sum += A[n] * B[n];
	else
		LOOP sum += A_(n) * B_(n);
	*C = sum;
}
void FN(dotpr2)(const REAL *A0, vDSP_Stride IA0, const REAL *A1, vDSP_Stride IA1, V(B), REAL *C0, REAL *C1, vDSP_Length N)
{
	REAL c0, c1;
	FN(dotpr)(A0, IA0, B, IB, &c0, N);
	FN(dotpr)(A1, IA1, B, IB, &c1, N);
	*C0 = c0;
	*C1 = c1;
}
void FN(distancesq)(V(A), V(B), REAL *C, vDSP_Length N)
{
	REASSOCIATE
	REAL sum = 0;
	LOOP { const REAL d = A_(n) - B_(n); sum += d * d; }
	*C = sum;
}

/* ---- windows ---- */

static vDSP_Length FN(window_length)(vDSP_Length N, int Flag) { return Flag & vDSP_HALF_WINDOW ? (N + 1) / 2 : N; }
#define WINDOW(name, expr) \
void FN(name)(REAL *C, vDSP_Length N, int Flag) \
{ \
	const vDSP_Length count = FN(window_length)(N, Flag); \
	for (vDSP_Length n = 0; n < count; n++) { \
		const double x = 2 * M_PI * (double)n / (double)N; \
		C[n] = (REAL)(expr); \
	} \
}
WINDOW(blkman_window, 0.42 - 0.5 * cos(x) + 0.08 * cos(2 * x))
WINDOW(hamm_window, 0.54 - 0.46 * cos(x))
WINDOW(hann_window, (Flag & vDSP_HANN_NORM ? 0.8165 : 0.5) * (1 - cos(x)))

/* ---- filters ---- */

void FN(conv)(V(A), const REAL *F, vDSP_Stride IF, W(C), vDSP_Length N, vDSP_Length P)
{
	LOOP FN(dotpr)(&A_(n), IA, F, IF, &C_(n), P);
}
void FN(desamp)(const REAL *A, vDSP_Stride DF, const REAL *F, REAL *C, vDSP_Length N, vDSP_Length P)
{
	LOOP FN(dotpr)(A + (vDSP_Stride)n * DF, 1, F, 1, C + n, P);
}
void FN(zrdesamp)(const SPLIT *A, vDSP_Stride DF, const REAL *F, const SPLIT *C, vDSP_Length N, vDSP_Length P)
{
	LOOP FN(dotpr2)(A->realp + (vDSP_Stride)n * DF, 1, A->imagp + (vDSP_Stride)n * DF, 1, F, 1, C->realp + n, C->imagp + n, P);
}
void FN(deq22)(V(A), const REAL *B, W(C), vDSP_Length N)
{
	for (vDSP_Length n = 2; n < N + 2; n++)
		C_(n) = A_(n) * B[0] + A_(n - 1) * B[1] + A_(n - 2) * B[2] - C_(n - 1) * B[3] - C_(n - 2) * B[4];
}

/* Levinson recursion for the symmetric Toeplitz system toeplitz(A) * F = C. */
void FN(wiener)(vDSP_Length L, const REAL *A, const REAL *C, REAL *F, REAL *P, int Flag, int *Error)
{
	(void)Flag; /* both modes solve the same normal equations */
	*Error = 0;
	if (!L)
		return;
	REAL energy = A[0];
	if (energy == 0) { *Error = 1; return; }
	P[0] = 1;
	F[0] = C[0] / energy;
	for (vDSP_Length m = 1; m < L; m++) {
		REAL reflection = 0, misfit = C[m];
		for (vDSP_Length j = 0; j < m; j++) {
			reflection -= P[j] * A[m - j];
			misfit -= F[j] * A[m - j];
		}
		reflection /= energy;
		P[m] = 0;
		for (vDSP_Length j = 0; j <= m / 2; j++) {
			const REAL x = P[j], y = P[m - j];
			P[j] = x + reflection * y;
			P[m - j] = y + reflection * x;
		}
		energy *= 1 - reflection * reflection;
		if (!(MATH(fabs)(energy) > 0)) { *Error = (int)m + 1; return; }
		const REAL gain = misfit / energy;
		F[m] = 0;
		for (vDSP_Length j = 0; j <= m; j++)
			F[j] += gain * P[m - j];
	}
}

/* Coefficients are b0 b1 b2 a1 a2 per section. Delay[2m] and Delay[2m+1] hold
 * the two previous samples of signal m; signal 0 is the input, signal M the output. */
struct BIQUAD_STRUCT { vDSP_Length sections; REAL k[]; };

BIQUAD_SETUP FN(biquad_CreateSetup)(const double *Coefficients, vDSP_Length M)
{
	BIQUAD_SETUP s = M && M <= SIZE_MAX / (8 * sizeof(double)) ? malloc(sizeof *s + 5 * M * sizeof(REAL)) : NULL;
	if (s) {
		s->sections = M;
		for (vDSP_Length i = 0; i < 5 * M; i++)
			s->k[i] = (REAL)Coefficients[i];
	}
	return s;
}
void FN(biquad_DestroySetup)(BIQUAD_SETUP Setup) { free(Setup); }

static inline REAL FN(biquad_step)(const REAL *k, REAL *d, const bool *active, vDSP_Length M, REAL x)
{
	for (vDSP_Length m = 0; m < M; m++, k += 5, d += 2) {
		const REAL y = active && !active[m] ? x : k[0] * x + k[1] * d[1] + k[2] * d[0] - k[3] * d[3] - k[4] * d[2];
		d[0] = d[1];
		d[1] = x;
		x = y;
	}
	d[0] = d[1];
	d[1] = x;
	return x;
}
void FN(biquad)(const struct BIQUAD_STRUCT *Setup, REAL *Delay, V(X), W(Y), vDSP_Length N)
{
	LOOP Y[(vDSP_Stride)n * IY] = FN(biquad_step)(Setup->k, Delay, NULL, Setup->sections, X[(vDSP_Stride)n * IX]);
}

/* Per channel: k[5M] live coefficients, t[5M] targets, d[2M+2] delay line. */
struct BIQUADM_STRUCT {
	vDSP_Length sections, channels;
	REAL rate, threshold;
	bool ramping;
	bool *active;
	REAL *k, *t, *d;
};
#define KINDEX(s, section, channel) (5 * ((channel) * (s)->sections + (section)))

static void FN(biquadm_set)(BIQUADM_SETUP s, const double *d, const float *f, bool immediate,
	vDSP_Length section, vDSP_Length channel, vDSP_Length sections, vDSP_Length channels)
{
	for (vDSP_Length m = 0; m < sections && section + m < s->sections; m++)
		for (vDSP_Length c = 0; c < channels && channel + c < s->channels; c++)
			for (int i = 0; i < 5; i++) {
				const vDSP_Length from = 5 * (m * channels + c) + i, to = KINDEX(s, section + m, channel + c) + i;
				s->t[to] = d ? (REAL)d[from] : (REAL)f[from];
				if (immediate)
					s->k[to] = s->t[to];
			}
}
BIQUADM_SETUP FN(biquadm_CreateSetup)(const double *Coefficients, vDSP_Length M, vDSP_Length N)
{
	if (!M || !N || M > 1 << 20 || N > 1 << 20)
		return NULL;
	BIQUADM_SETUP s = calloc(1, sizeof *s + N * (12 * M + 2) * sizeof(REAL) + M * sizeof(bool));
	if (!s)
		return NULL;
	s->sections = M;
	s->channels = N;
	s->k = (REAL *)(s + 1);
	s->t = s->k + 5 * M * N;
	s->d = s->t + 5 * M * N;
	s->active = (bool *)(s->d + (2 * M + 2) * N);
	memset(s->active, 1, M);
	FN(biquadm_set)(s, Coefficients, NULL, true, 0, 0, M, N);
	return s;
}
void FN(biquadm_DestroySetup)(BIQUADM_SETUP Setup) { free(Setup); }
void FN(biquadm_ResetState)(BIQUADM_SETUP Setup)
{
	memset(Setup->d, 0, (2 * Setup->sections + 2) * Setup->channels * sizeof(REAL));
}
void FN(biquadm_CopyState)(BIQUADM_SETUP Destination, const struct BIQUADM_STRUCT *Source)
{
	if (Destination->sections == Source->sections && Destination->channels == Source->channels)
		memcpy(Destination->d, Source->d, (2 * Source->sections + 2) * Source->channels * sizeof(REAL));
}
void FN(biquadm)(BIQUADM_SETUP Setup, const REAL **X, vDSP_Stride IX, REAL **Y, vDSP_Stride IY, vDSP_Length N)
{
	const vDSP_Length M = Setup->sections;
	bool moving = false;
	for (vDSP_Length c = 0; c < Setup->channels; c++) {
		REAL *k = Setup->k + 5 * M * c, *d = Setup->d + (2 * M + 2) * c;
		const REAL *t = Setup->t + 5 * M * c;
		LOOP {
			if (Setup->ramping)
				for (vDSP_Length i = 0; i < 5 * M; i++) {
					const REAL left = t[i] - k[i];
					k[i] = MATH(fabs)(left) <= Setup->threshold ? t[i] : k[i] + left * Setup->rate;
				}
			Y[c][(vDSP_Stride)n * IY] = FN(biquad_step)(k, d, Setup->active, M, X[c][(vDSP_Stride)n * IX]);
		}
		for (vDSP_Length i = 0; i < 5 * M; i++)
			moving |= k[i] != t[i];
	}
	Setup->ramping = moving;
}

/* ---- matrices and images ---- */

void FN(mmul)(V(A), V(B), W(C), vDSP_Length M, vDSP_Length N, vDSP_Length P)
{
	for (vDSP_Length m = 0; m < M; m++)
		LOOP FN(dotpr)(&A_(m * P), IA, &B_(n), IB * (vDSP_Stride)N, &C_(m * N + n), P);
}
void FN(mtrans)(V(A), W(C), vDSP_Length M, vDSP_Length N)
{
	if ((const REAL *)C == A && M == N) {
		for (vDSP_Length m = 0; m < M; m++)
			for (vDSP_Length n = m + 1; n < N; n++) {
				const REAL t = C_(m * N + n);
				C_(m * N + n) = C_(n * M + m);
				C_(n * M + m) = t;
			}
		return;
	}
	for (vDSP_Length m = 0; m < M; m++)
		LOOP C_(m * N + n) = A_(n * M + m);
}
void FN(mmov)(const REAL *A, REAL *C, vDSP_Length M, vDSP_Length N, vDSP_Length TA, vDSP_Length TC)
{
	LOOP memmove(C + n * TC, A + n * TA, M * sizeof(REAL));
}
/* Pixels whose P x Q neighbourhood leaves the image are written as zero. */
void FN(imgfir)(const REAL *A, vDSP_Length NR, vDSP_Length NC, const REAL *F, REAL *C, vDSP_Length P, vDSP_Length Q)
{
	REASSOCIATE
	memset(C, 0, NR * NC * sizeof(REAL));
	for (vDSP_Length r = 0; r + P <= NR; r++)
		for (vDSP_Length c = 0; c + Q <= NC; c++) {
			REAL sum = 0;
			for (vDSP_Length p = 0; p < P; p++)
				for (vDSP_Length q = 0; q < Q; q++)
					sum += A[(r + p) * NC + c + q] * F[p * Q + q];
			C[(r + (P - 1) / 2) * NC + c + (Q - 1) / 2] = sum;
		}
}
void FN(f3x3)(const REAL *A, vDSP_Length NR, vDSP_Length NC, const REAL *F, REAL *C) { FN(imgfir)(A, NR, NC, F, C, 3, 3); }
void FN(f5x5)(const REAL *A, vDSP_Length NR, vDSP_Length NC, const REAL *F, REAL *C) { FN(imgfir)(A, NR, NC, F, C, 5, 5); }

/* ---- complex vectors ---- */

#define CV COMPLEX
static inline CV FN(c)(REAL r, REAL i) { return (CV){r, i}; }
static inline CV FN(cadd)(CV a, CV b) { return FN(c)(a.real + b.real, a.imag + b.imag); }
static inline CV FN(csub)(CV a, CV b) { return FN(c)(a.real - b.real, a.imag - b.imag); }
static inline CV FN(cmul)(CV a, CV b) { return FN(c)(a.real * b.real - a.imag * b.imag, a.real * b.imag + a.imag * b.real); }
static inline CV FN(conj)(CV a) { return FN(c)(a.real, -a.imag); }
static inline CV FN(cdiv)(CV a, CV b)
{
	const REAL d = b.real * b.real + b.imag * b.imag;
	return FN(c)((a.real * b.real + a.imag * b.imag) / d, (a.imag * b.real - a.real * b.imag) / d);
}
#define ADD FN(cadd)
#define SUB FN(csub)
#define MUL FN(cmul)
#define CONJ FN(conj)
#define GET(z, n) FN(c)(RE(z, n), IM(z, n))
#define PUT(z, n, v) do { const CV v_ = (v); RE(z, n) = v_.real; IM(z, n) = v_.imag; } while (0)

void FN(zvabs)(Z(A), W(C), vDSP_Length N) { LOOP C_(n) = MATH(sqrt)(RE(A, n) * RE(A, n) + IM(A, n) * IM(A, n)); }
void FN(zvmags)(Z(A), W(C), vDSP_Length N) { LOOP C_(n) = RE(A, n) * RE(A, n) + IM(A, n) * IM(A, n); }
void FN(zvphas)(Z(A), W(C), vDSP_Length N) { LOOP C_(n) = MATH(atan2)(IM(A, n), RE(A, n)); }
void FN(zvmgsa)(Z(A), V(B), W(C), vDSP_Length N) { LOOP C_(n) = RE(A, n) * RE(A, n) + IM(A, n) * IM(A, n) + B_(n); }
void FN(zvadd)(Z(A), Z(B), Z(C), vDSP_Length N) { LOOP PUT(C, n, ADD(GET(A, n), GET(B, n))); }
void FN(zvsub)(Z(A), Z(B), Z(C), vDSP_Length N) { LOOP PUT(C, n, SUB(GET(A, n), GET(B, n))); }
void FN(zvcmul)(Z(A), Z(B), Z(C), vDSP_Length N) { LOOP PUT(C, n, MUL(CONJ(GET(A, n)), GET(B, n))); }
void FN(zvmul)(Z(A), Z(B), Z(C), vDSP_Length N, int Conjugate)
{
	if (Conjugate < 0)
		FN(zvcmul)(A, IA, B, IB, C, IC, N);
	else
		LOOP PUT(C, n, MUL(GET(A, n), GET(B, n)));
}
void FN(zvdiv)(Z(B), Z(A), Z(C), vDSP_Length N) { LOOP PUT(C, n, FN(cdiv)(GET(A, n), GET(B, n))); }
void FN(zvcma)(Z(A), Z(B), Z(C), Z(D), vDSP_Length N) { LOOP PUT(D, n, ADD(MUL(CONJ(GET(A, n)), GET(B, n)), GET(C, n))); }
void FN(zvma)(Z(A), Z(B), Z(C), Z(D), vDSP_Length N) { LOOP PUT(D, n, ADD(MUL(GET(A, n), GET(B, n)), GET(C, n))); }
void FN(zvmmaa)(Z(A), Z(B), Z(C), Z(D), Z(E), Z(F), vDSP_Length N)
{
	LOOP PUT(F, n, ADD(ADD(MUL(GET(A, n), GET(B, n)), MUL(GET(C, n), GET(D, n))), GET(E, n)));
}
void FN(zvconj)(Z(A), Z(C), vDSP_Length N) { LOOP PUT(C, n, CONJ(GET(A, n))); }
void FN(zvneg)(Z(A), Z(C), vDSP_Length N) { LOOP PUT(C, n, FN(c)(-RE(A, n), -IM(A, n))); }
void FN(zvmov)(Z(A), Z(C), vDSP_Length N) { LOOP PUT(C, n, GET(A, n)); }
void FN(zvfill)(const SPLIT *A, Z(C), vDSP_Length N) { const CV a = {*A->realp, *A->imagp}; LOOP PUT(C, n, a); }
void FN(zvsma)(Z(A), const SPLIT *B, Z(C), Z(D), vDSP_Length N)
{
	const CV b = {*B->realp, *B->imagp};
	LOOP PUT(D, n, ADD(MUL(GET(A, n), b), GET(C, n)));
}
void FN(zvzsml)(Z(A), const SPLIT *B, Z(C), vDSP_Length N)
{
	const CV b = {*B->realp, *B->imagp};
	LOOP PUT(C, n, MUL(GET(A, n), b));
}
void FN(zrvadd)(Z(A), V(B), Z(C), vDSP_Length N) { LOOP PUT(C, n, FN(c)(RE(A, n) + B_(n), IM(A, n))); }
void FN(zrvsub)(Z(A), V(B), Z(C), vDSP_Length N) { LOOP PUT(C, n, FN(c)(RE(A, n) - B_(n), IM(A, n))); }
void FN(zrvmul)(Z(A), V(B), Z(C), vDSP_Length N) { LOOP { const REAL b = B_(n); PUT(C, n, FN(c)(RE(A, n) * b, IM(A, n) * b)); } }
void FN(zrvdiv)(Z(A), V(B), Z(C), vDSP_Length N) { LOOP { const REAL b = B_(n); PUT(C, n, FN(c)(RE(A, n) / b, IM(A, n) / b)); } }

static CV FN(zdot)(Z(A), Z(B), vDSP_Length N)
{
	REASSOCIATE
	REAL r = 0, i = 0;
	LOOP {
		r += RE(A, n) * RE(B, n) - IM(A, n) * IM(B, n);
		i += RE(A, n) * IM(B, n) + IM(A, n) * RE(B, n);
	}
	return FN(c)(r, i);
}
void FN(zdotpr)(Z(A), Z(B), const SPLIT *C, vDSP_Length N)
{
	const CV sum = FN(zdot)(A, IA, B, IB, N);
	*C->realp = sum.real;
	*C->imagp = sum.imag;
}
void FN(zidotpr)(Z(A), Z(B), const SPLIT *C, vDSP_Length N)
{
	CV sum = {0, 0};
	LOOP sum = ADD(sum, MUL(CONJ(GET(A, n)), GET(B, n)));
	*C->realp = sum.real;
	*C->imagp = sum.imag;
}
void FN(zrdotpr)(Z(A), V(B), const SPLIT *C, vDSP_Length N)
{
	FN(dotpr2)(A->realp, IA, A->imagp, IA, B, IB, C->realp, C->imagp, N);
}
void FN(zconv)(Z(A), Z(F), Z(C), vDSP_Length N, vDSP_Length P)
{
	LOOP {
		const SPLIT a = {&RE(A, n), &IM(A, n)};
		PUT(C, n, FN(zdot)(&a, IA, F, IF, P));
	}
}
static CV FN(zmdot)(Z(A), Z(B), vDSP_Length m, vDSP_Length n, vDSP_Length N, vDSP_Length P)
{
	const SPLIT a = {&RE(A, m * P), &IM(A, m * P)}, b = {&RE(B, n), &IM(B, n)};
	return FN(zdot)(&a, IA, &b, IB * (vDSP_Stride)N, P);
}
#define ZMAT for (vDSP_Length m = 0; m < M; m++) LOOP
void FN(zmmul)(Z(A), Z(B), Z(C), vDSP_Length M, vDSP_Length N, vDSP_Length P)
{ ZMAT PUT(C, m * N + n, FN(zmdot)(A, IA, B, IB, m, n, N, P)); }
void FN(zmma)(Z(A), Z(B), Z(C), Z(D), vDSP_Length M, vDSP_Length N, vDSP_Length P)
{ ZMAT PUT(D, m * N + n, ADD(FN(zmdot)(A, IA, B, IB, m, n, N, P), GET(C, m * N + n))); }
void FN(zmms)(Z(A), Z(B), Z(C), Z(D), vDSP_Length M, vDSP_Length N, vDSP_Length P)
{ ZMAT PUT(D, m * N + n, SUB(FN(zmdot)(A, IA, B, IB, m, n, N, P), GET(C, m * N + n))); }
void FN(zmsm)(Z(A), Z(B), Z(C), Z(D), vDSP_Length M, vDSP_Length N, vDSP_Length P)
{ ZMAT PUT(D, m * N + n, SUB(GET(C, m * N + n), FN(zmdot)(A, IA, B, IB, m, n, N, P))); }

/* Spectral accumulators add to their output so callers can average segments. */
void FN(zaspec)(const SPLIT *A, REAL *C, vDSP_Length N) { LOOP C[n] += A->realp[n] * A->realp[n] + A->imagp[n] * A->imagp[n]; }
void FN(zcspec)(const SPLIT *A, const SPLIT *B, const SPLIT *C, vDSP_Length N)
{
	const vDSP_Stride IA = 1, IB = 1, IC = 1;
	LOOP PUT(C, n, ADD(GET(C, n), MUL(CONJ(GET(A, n)), GET(B, n))));
}
void FN(zcoher)(const REAL *A, const REAL *B, const SPLIT *C, REAL *D, vDSP_Length N)
{
	LOOP D[n] = (C->realp[n] * C->realp[n] + C->imagp[n] * C->imagp[n]) / (A[n] * B[n]);
}
void FN(ztrans)(const REAL *A, const SPLIT *B, const SPLIT *C, vDSP_Length N)
{
	LOOP { const REAL a = A[n]; C->realp[n] = B->realp[n] / a; C->imagp[n] = B->imagp[n] / a; }
}

/* Interleaved strides count REALs, so a packed complex vector has stride 2. */
void FN(ctoz)(const COMPLEX *C, vDSP_Stride IC, const SPLIT *Z, vDSP_Stride IZ, vDSP_Length N)
{
	const REAL *c = (const REAL *)C;
	LOOP { RE(Z, n) = c[(vDSP_Stride)n * IC]; IM(Z, n) = c[(vDSP_Stride)n * IC + 1]; }
}
void FN(ztoc)(const SPLIT *Z, vDSP_Stride IZ, COMPLEX *C, vDSP_Stride IC, vDSP_Length N)
{
	REAL *c = (REAL *)C;
	LOOP { c[(vDSP_Stride)n * IC] = RE(Z, n); c[(vDSP_Stride)n * IC + 1] = IM(Z, n); }
}
void FN(polar)(V(A), W(C), vDSP_Length N)
{
	LOOP {
		const REAL x = A_(n), y = (&A_(n))[1];
		C_(n) = MATH(sqrt)(x * x + y * y);
		(&C_(n))[1] = MATH(atan2)(y, x);
	}
}
void FN(rect)(V(A), W(C), vDSP_Length N)
{
	LOOP {
		const REAL radius = A_(n), angle = (&A_(n))[1];
		C_(n) = radius * MATH(cos)(angle);
		(&C_(n))[1] = radius * MATH(sin)(angle);
	}
}

/* ---- conversions ---- */

#define FIX(name, type, expr) \
void FN(name)(V(A), type *C, vDSP_Stride IC, vDSP_Length N) { LOOP { const REAL a = A_(n); C_(n) = (type)(expr); } }
#define FLT(name, type) \
void FN(name)(const type *A, vDSP_Stride IA, W(C), vDSP_Length N) { LOOP C_(n) = (REAL)A_(n); }
FIX(vfix8, char, a) FIX(vfix16, short, a) FIX(vfix32, int, a)
FIX(vfixu8, unsigned char, a) FIX(vfixu16, unsigned short, a) FIX(vfixu32, unsigned int, a)
FIX(vfixr8, char, MATH(rint)(a)) FIX(vfixr16, short, MATH(rint)(a)) FIX(vfixr32, int, MATH(rint)(a))
FIX(vfixru8, unsigned char, MATH(rint)(a)) FIX(vfixru16, unsigned short, MATH(rint)(a)) FIX(vfixru32, unsigned int, MATH(rint)(a))
FLT(vflt8, char) FLT(vflt16, short) FLT(vflt32, int)
FLT(vfltu8, unsigned char) FLT(vfltu16, unsigned short) FLT(vfltu32, unsigned int)

/* ---- transforms ----
 *
 * Forward transforms use exp(-2*pi*i*n*k/N). Complex results are unscaled.
 * Packed real forward results are twice the mathematical transform, with the
 * real DC term in realp[0] and the real Nyquist term in imagp[0].
 */

typedef struct { REAL *re, *im; } FN(roots);

/* re[h+k], im[h+k] = exp(-pi*i*k/h) for each power of two h and k < h, so one
 * table serves every transform up to its size with contiguous twiddles. */
static bool FN(stage_roots)(FN(roots) *t, vDSP_Length n)
{
	if (n < 2)
		n = 2;
	if (!(t->re = malloc(2 * n * sizeof(REAL))))
		return false;
	t->im = t->re + n;
	for (vDSP_Length h = 1; h < n; h *= 2)
		for (vDSP_Length k = 0; k < h; k++) {
			t->re[h + k] = (REAL)cos(M_PI * (double)k / (double)h);
			t->im[h + k] = (REAL)-sin(M_PI * (double)k / (double)h);
		}
	return true;
}
/* re[j], im[j] = exp(-2*pi*i*j/n) */
static bool FN(circle)(FN(roots) *t, vDSP_Length n)
{
	if (!(t->re = malloc(2 * n * sizeof(REAL))))
		return false;
	t->im = t->re + n;
	for (vDSP_Length j = 0; j < n; j++) {
		t->re[j] = (REAL)cos(2 * M_PI * (double)j / (double)n);
		t->im[j] = (REAL)-sin(2 * M_PI * (double)j / (double)n);
	}
	return true;
}

__attribute__((always_inline))
static inline void FN(fft_body)(const FN(roots) *t, REAL *restrict re, REAL *restrict im, vDSP_Stride s, vDSP_Length log2n, REAL sign)
{
	const vDSP_Length n = (vDSP_Length)1 << log2n;
	for (vDSP_Length i = 1, j = 0; i < n; i++) {
		vDSP_Length bit = n >> 1;
		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j) {
			const REAL r = re[i * s], m = im[i * s];
			re[i * s] = re[j * s]; im[i * s] = im[j * s];
			re[j * s] = r; im[j * s] = m;
		}
	}
	for (vDSP_Length h = 1; h < n; h *= 2) {
		const REAL *restrict wr = t->re + h, *restrict wi = t->im + h;
		for (vDSP_Length base = 0; base < n; base += 2 * h) {
			REAL *restrict ar = re + base * s, *restrict ai = im + base * s;
			REAL *restrict br = ar + h * s, *restrict bi = ai + h * s;
			for (vDSP_Length k = 0; k < h; k++) {
				const REAL w = sign * wi[k];
				const REAL r = br[k * s] * wr[k] - bi[k * s] * w, m = br[k * s] * w + bi[k * s] * wr[k];
				br[k * s] = ar[k * s] - r; bi[k * s] = ai[k * s] - m;
				ar[k * s] += r; ai[k * s] += m;
			}
		}
	}
}
static void FN(fft)(const FN(roots) *t, REAL *re, REAL *im, vDSP_Stride s, vDSP_Length log2n, int direction)
{
	const REAL sign = direction >= 0 ? 1 : -1;
	if (s == 1)
		FN(fft_body)(t, re, im, 1, log2n, sign);
	else
		FN(fft_body)(t, re, im, s, log2n, sign);
}

/* Converts between the half-length complex transform of a packed real signal
 * and its packed spectrum. root[k*rs] = exp(-2*pi*i*k/(2*half)). */
static void FN(unpack)(const REAL *wr, const REAL *wi, vDSP_Length rs, REAL *re, REAL *im, vDSP_Stride s, vDSP_Length half, int direction)
{
	const REAL scale = direction >= 0 ? 2 : 1, a = re[0], b = im[0];
	re[0] = scale * (a + b);
	im[0] = scale * (a - b);
	for (vDSP_Length k = 1; k <= half / 2; k++) {
		REAL *zr = re + k * s, *zi = im + k * s, *yr = re + (half - k) * s, *yi = im + (half - k) * s;
		const CV w = FN(c)(wr[k * rs], wi[k * rs]);
		const CV even = FN(c)(*zr + *yr, *zi - *yi), odd = FN(c)(*zr - *yr, *zi + *yi);
		CV z, y;
		if (direction >= 0) {
			const CV o = MUL(w, FN(c)(odd.imag, -odd.real));
			z = ADD(even, o);
			y = CONJ(SUB(even, o));
		} else {
			const CV o = MUL(odd, CONJ(w));
			z = FN(c)(even.real - o.imag, even.imag + o.real);
			y = FN(c)(even.real + o.imag, o.real - even.imag);
		}
		*zr = z.real; *zi = z.imag;
		*yr = y.real; *yi = y.imag;
	}
}
static void FN(rfft)(const FN(roots) *t, REAL *re, REAL *im, vDSP_Stride s, vDSP_Length log2n, int direction)
{
	if (!log2n)
		return;
	const vDSP_Length half = (vDSP_Length)1 << (log2n - 1);
	if (direction >= 0)
		FN(fft)(t, re, im, s, log2n - 1, direction);
	FN(unpack)(t->re + half, t->im + half, 1, re, im, s, half, direction);
	if (direction < 0)
		FN(fft)(t, re, im, s, log2n - 1, direction);
}

/* factor * 2^log2m points. circle holds exp(-2*pi*i*j/(factor*m)) at stride cs.
 * Input may be the output buffers; partial overlap is not supported. */
static void FN(mixed)(const FN(roots) *t, const FN(roots) *circle, vDSP_Length cs, vDSP_Length factor, vDSP_Length log2m,
	const REAL *ir, const REAL *ii, vDSP_Stride is, REAL *or, REAL *oi, vDSP_Stride os, int direction)
{
	const vDSP_Length m = (vDSP_Length)1 << log2m, n = factor * m;
	const REAL sign = direction >= 0 ? 1 : -1;
	/* ponytail: long in-place transforms allocate; give setups a scratch pool if one shows up on an audio thread. */
	REAL stack[2048], *heap = NULL;
	if (factor > 1 && (ir == or || ii == oi || ir == oi || ii == or)) {
		REAL *copy = 2 * n <= sizeof stack / sizeof *stack ? stack : (heap = malloc(2 * n * sizeof(REAL)));
		if (!copy)
			abort();
		for (vDSP_Length j = 0; j < n; j++) {
			copy[j] = ir[(vDSP_Stride)j * is];
			copy[n + j] = ii[(vDSP_Stride)j * is];
		}
		ir = copy; ii = copy + n; is = 1;
	}
	for (vDSP_Length f = 0; f < factor; f++) {
		REAL *r = or + (vDSP_Stride)(f * m) * os, *i = oi + (vDSP_Stride)(f * m) * os;
		for (vDSP_Length j = 0; j < m; j++) {
			const REAL a = ir[(vDSP_Stride)(f + factor * j) * is], b = ii[(vDSP_Stride)(f + factor * j) * is];
			r[(vDSP_Stride)j * os] = a;
			i[(vDSP_Stride)j * os] = b;
		}
		FN(fft)(t, r, i, os, log2m, direction);
	}
	for (vDSP_Length k = 0; factor > 1 && k < m; k++) {
		CV g[15];
		for (vDSP_Length f = 0; f < factor; f++) {
			const vDSP_Length w = f * k * cs, at = f * m + k;
			g[f] = MUL(FN(c)(or[(vDSP_Stride)at * os], oi[(vDSP_Stride)at * os]), FN(c)(circle->re[w], sign * circle->im[w]));
		}
		for (vDSP_Length j = 0; j < factor; j++) {
			CV sum = g[0];
			for (vDSP_Length f = 1; f < factor; f++) {
				const vDSP_Length w = f * j % factor * m * cs;
				sum = ADD(sum, MUL(g[f], FN(c)(circle->re[w], sign * circle->im[w])));
			}
			or[(vDSP_Stride)(j * m + k) * os] = sum.real;
			oi[(vDSP_Stride)(j * m + k) * os] = sum.imag;
		}
	}
	free(heap);
}

struct FFT_STRUCT { vDSP_Length log2n; FN(roots) stages, circle3, circle5; };

void FN(destroy_fftsetup)(FFT_SETUP Setup)
{
	if (Setup) {
		free(Setup->stages.re);
		free(Setup->circle3.re);
		free(Setup->circle5.re);
		free(Setup);
	}
}
FFT_SETUP FN(create_fftsetup)(vDSP_Length Log2N, FFTRadix Radix)
{
	if (Log2N > 30 || Radix < kFFTRadix2 || Radix > kFFTRadix5)
		return NULL;
	FFT_SETUP s = calloc(1, sizeof *s);
	const vDSP_Length n = (vDSP_Length)1 << Log2N;
	if (!s)
		return NULL;
	s->log2n = Log2N;
	if (!FN(stage_roots)(&s->stages, n)
		|| (Radix == kFFTRadix3 && !FN(circle)(&s->circle3, 3 * n))
		|| (Radix == kFFTRadix5 && !FN(circle)(&s->circle5, 5 * n))) {
		FN(destroy_fftsetup)(s);
		return NULL;
	}
	return s;
}

static void FN(copy)(const SPLIT *A, vDSP_Stride IA, const SPLIT *C, vDSP_Stride IC, vDSP_Length N)
{
	if (A->realp != C->realp || A->imagp != C->imagp || IA != IC)
		LOOP PUT(C, n, GET(A, n));
}
#define ELEMENTS(real) (((vDSP_Length)1 << Log2N) >> (real))
/* The buffered ("t") entry points take scratch space these kernels do not need. */
#define FFT_FAMILY(k, kernel, real) \
void FN(fft_##k##ip)(FFT_SETUP Setup, Z(C), vDSP_Length Log2N, FFTDirection Direction) \
{ kernel(&Setup->stages, C->realp, C->imagp, IC, Log2N, Direction); } \
void FN(fft_##k##ipt)(FFT_SETUP Setup, Z(C), const SPLIT *Buffer, vDSP_Length Log2N, FFTDirection Direction) \
{ (void)Buffer; FN(fft_##k##ip)(Setup, C, IC, Log2N, Direction); } \
void FN(fft_##k##op)(FFT_SETUP Setup, Z(A), Z(C), vDSP_Length Log2N, FFTDirection Direction) \
{ FN(copy)(A, IA, C, IC, ELEMENTS(real)); FN(fft_##k##ip)(Setup, C, IC, Log2N, Direction); } \
void FN(fft_##k##opt)(FFT_SETUP Setup, Z(A), Z(C), const SPLIT *Buffer, vDSP_Length Log2N, FFTDirection Direction) \
{ (void)Buffer; FN(fft_##k##op)(Setup, A, IA, C, IC, Log2N, Direction); } \
void FN(fftm_##k##op)(FFT_SETUP Setup, Z(A), vDSP_Stride IMA, Z(C), vDSP_Stride IMC, vDSP_Length Log2N, vDSP_Length M, FFTDirection Direction) \
{ \
	for (vDSP_Length m = 0; m < M; m++) { \
		const SPLIT a = {A->realp + (vDSP_Stride)m * IMA, A->imagp + (vDSP_Stride)m * IMA}; \
		const SPLIT c = {C->realp + (vDSP_Stride)m * IMC, C->imagp + (vDSP_Stride)m * IMC}; \
		FN(fft_##k##op)(Setup, &a, IA, &c, IC, Log2N, Direction); \
	} \
} \
void FN(fftm_##k##opt)(FFT_SETUP Setup, Z(A), vDSP_Stride IMA, Z(C), vDSP_Stride IMC, const SPLIT *Buffer, vDSP_Length Log2N, vDSP_Length M, FFTDirection Direction) \
{ (void)Buffer; FN(fftm_##k##op)(Setup, A, IA, IMA, C, IC, IMC, Log2N, M, Direction); } \
void FN(fftm_##k##ip)(FFT_SETUP Setup, Z(C), vDSP_Stride IMC, vDSP_Length Log2N, vDSP_Length M, FFTDirection Direction) \
{ FN(fftm_##k##op)(Setup, C, IC, IMC, C, IC, IMC, Log2N, M, Direction); } \
void FN(fftm_##k##ipt)(FFT_SETUP Setup, Z(C), vDSP_Stride IMC, const SPLIT *Buffer, vDSP_Length Log2N, vDSP_Length M, FFTDirection Direction) \
{ (void)Buffer; FN(fftm_##k##ip)(Setup, C, IC, IMC, Log2N, M, Direction); } \
void FN(fft2d_##k##ip)(FFT_SETUP Setup, const SPLIT *C, vDSP_Stride IC0, vDSP_Stride IC1, vDSP_Length Log2N0, vDSP_Length Log2N1, FFTDirection Direction) \
{ \
	if (!IC1) \
		IC1 = IC0 * (vDSP_Stride)(((vDSP_Length)1 << Log2N0) >> (real)); \
	FN(fft2d_##k)(&Setup->stages, C->realp, C->imagp, IC0, IC1, Log2N0, Log2N1, Direction); \
} \
void FN(fft2d_##k##ipt)(FFT_SETUP Setup, const SPLIT *C, vDSP_Stride IC0, vDSP_Stride IC1, const SPLIT *Buffer, vDSP_Length Log2N0, vDSP_Length Log2N1, FFTDirection Direction) \
{ (void)Buffer; FN(fft2d_##k##ip)(Setup, C, IC0, IC1, Log2N0, Log2N1, Direction); } \
void FN(fft2d_##k##op)(FFT_SETUP Setup, const SPLIT *A, vDSP_Stride IA0, vDSP_Stride IA1, const SPLIT *C, vDSP_Stride IC0, vDSP_Stride IC1, vDSP_Length Log2N0, vDSP_Length Log2N1, FFTDirection Direction) \
{ \
	const vDSP_Length N = ((vDSP_Length)1 << Log2N0) >> (real); \
	if (!IA1) IA1 = IA0 * (vDSP_Stride)N; \
	if (!IC1) IC1 = IC0 * (vDSP_Stride)N; \
	for (vDSP_Length m = 0; m < (vDSP_Length)1 << Log2N1; m++) { \
		const SPLIT a = {A->realp + (vDSP_Stride)m * IA1, A->imagp + (vDSP_Stride)m * IA1}; \
		const SPLIT c = {C->realp + (vDSP_Stride)m * IC1, C->imagp + (vDSP_Stride)m * IC1}; \
		FN(copy)(&a, IA0, &c, IC0, N); \
	} \
	FN(fft2d_##k##ip)(Setup, C, IC0, IC1, Log2N0, Log2N1, Direction); \
} \
void FN(fft2d_##k##opt)(FFT_SETUP Setup, const SPLIT *A, vDSP_Stride IA0, vDSP_Stride IA1, const SPLIT *C, vDSP_Stride IC0, vDSP_Stride IC1, const SPLIT *Buffer, vDSP_Length Log2N0, vDSP_Length Log2N1, FFTDirection Direction) \
{ (void)Buffer; FN(fft2d_##k##op)(Setup, A, IA0, IA1, C, IC0, IC1, Log2N0, Log2N1, Direction); }

static void FN(fft2d_z)(const FN(roots) *t, REAL *re, REAL *im, vDSP_Stride s0, vDSP_Stride s1, vDSP_Length log0, vDSP_Length log1, int direction)
{
	for (vDSP_Length row = 0; row < (vDSP_Length)1 << log1; row++)
		FN(fft)(t, re + (vDSP_Stride)row * s1, im + (vDSP_Stride)row * s1, s0, log0, direction);
	for (vDSP_Length col = 0; col < (vDSP_Length)1 << log0; col++)
		FN(fft)(t, re + (vDSP_Stride)col * s0, im + (vDSP_Stride)col * s0, s1, log1, direction);
}

/* Column 0 holds the DC column in realp and the Nyquist column in imagp. Both
 * are transforms of real sequences and are stored packed down the rows: row 0
 * and row 1 are bins 0 and N1/2, rows 2k and 2k+1 are Re and Im of bin k. */
static void FN(edge_column)(const FN(roots) *t, REAL *re, REAL *im, vDSP_Stride s, vDSP_Length log2n, int direction)
{
	const vDSP_Length n = (vDSP_Length)1 << log2n;
	REAL stack[2048], *heap = NULL;
	if (n < 2)
		return;
	REAL *r = 2 * n <= sizeof stack / sizeof *stack ? stack : (heap = malloc(2 * n * sizeof(REAL)));
	if (!r)
		abort();
	REAL *m = r + n;
	for (vDSP_Length k = 0; k < n; k++) {
		r[k] = re[(vDSP_Stride)k * s];
		m[k] = im[(vDSP_Stride)k * s];
	}
	if (direction >= 0) {
		FN(fft)(t, r, m, 1, log2n, direction);
		re[0] = r[0]; im[0] = m[0];
		re[s] = r[n / 2]; im[s] = m[n / 2];
		for (vDSP_Length k = 1; k < n / 2; k++) {
			const vDSP_Stride a = (vDSP_Stride)(2 * k) * s, b = a + s;
			re[a] = (r[k] + r[n - k]) / 2; re[b] = (m[k] - m[n - k]) / 2;
			im[a] = (m[k] + m[n - k]) / 2; im[b] = (r[n - k] - r[k]) / 2;
		}
	} else {
		const REAL middle_r = r[1], middle_m = m[1];
		REAL *out_r = r, *out_m = m;
		/* Expand in the caller's column, then transform back in place. */
		re[0] = out_r[0]; im[0] = out_m[0];
		re[(vDSP_Stride)(n / 2) * s] = middle_r; im[(vDSP_Stride)(n / 2) * s] = middle_m;
		for (vDSP_Length k = 1; k < n / 2; k++) {
			const REAL dr = r[2 * k], di = r[2 * k + 1], qr = m[2 * k], qi = m[2 * k + 1];
			re[(vDSP_Stride)k * s] = dr - qi; im[(vDSP_Stride)k * s] = di + qr;
			re[(vDSP_Stride)(n - k) * s] = dr + qi; im[(vDSP_Stride)(n - k) * s] = qr - di;
		}
		FN(fft)(t, re, im, s, log2n, direction);
	}
	free(heap);
}
static void FN(fft2d_zr)(const FN(roots) *t, REAL *re, REAL *im, vDSP_Stride s0, vDSP_Stride s1, vDSP_Length log0, vDSP_Length log1, int direction)
{
	const vDSP_Length rows = (vDSP_Length)1 << log1, cols = ((vDSP_Length)1 << log0) / 2;
	for (vDSP_Length row = 0; direction >= 0 && row < rows; row++)
		FN(rfft)(t, re + (vDSP_Stride)row * s1, im + (vDSP_Stride)row * s1, s0, log0, direction);
	FN(edge_column)(t, re, im, s1, log1, direction);
	for (vDSP_Length col = 1; col < cols; col++)
		FN(fft)(t, re + (vDSP_Stride)col * s0, im + (vDSP_Stride)col * s0, s1, log1, direction);
	for (vDSP_Length row = 0; direction < 0 && row < rows; row++)
		FN(rfft)(t, re + (vDSP_Stride)row * s1, im + (vDSP_Stride)row * s1, s0, log0, direction);
}
FFT_FAMILY(z, FN(fft), 0)
FFT_FAMILY(zr, FN(rfft), 1)

#define FFT_ODD(f) \
void FN(fft##f##_zop)(FFT_SETUP Setup, Z(A), Z(C), vDSP_Length Log2N, FFTDirection Direction) \
{ \
	if (Setup->circle##f.re && Log2N <= Setup->log2n) \
		FN(mixed)(&Setup->stages, &Setup->circle##f, (vDSP_Length)1 << (Setup->log2n - Log2N), f, Log2N, \
			A->realp, A->imagp, IA, C->realp, C->imagp, IC, Direction); \
}
FFT_ODD(3)
FFT_ODD(5)

/* Shared plan for the DFT and DCT entry points; users is guarded by atomics so
 * setups made from one another can be released in any order. */
typedef struct FN(plan) {
	atomic_int users;
	vDSP_Length length;
	FN(roots) stages, circle, shift;
} FN(plan);
struct DFT_STRUCT { FN(plan) *plan; vDSP_Length factor, log2m; int kind, direction; };
enum { FN(kind_any) = 0, FN(kind_complex), FN(kind_real), FN(kind_dct2), FN(kind_dct3), FN(kind_dct4) };

static bool FN(factorize)(vDSP_Length n, vDSP_Length minimum, vDSP_Length *factor, vDSP_Length *log2m)
{
	vDSP_Length shift = 0;
	while (n && !(n & 1)) {
		n >>= 1;
		shift++;
	}
	*factor = n;
	*log2m = shift;
	return shift >= minimum && shift <= 28 && (n == 1 || n == 3 || n == 5 || n == 15);
}
void FN(DFT_DestroySetup)(DFT_SETUP Setup)
{
	if (!Setup)
		return;
	if (atomic_fetch_sub(&Setup->plan->users, 1) == 1) {
		free(Setup->plan->stages.re);
		free(Setup->plan->circle.re);
		free(Setup->plan->shift.re);
		free(Setup->plan);
	}
	free(Setup);
}
static DFT_SETUP FN(dft_create)(DFT_SETUP Previous, vDSP_Length Length, vDSP_Length minimum, int kind, int direction)
{
	vDSP_Length factor, log2m;
	if (!FN(factorize)(Length, minimum, &factor, &log2m))
		return NULL;
	DFT_SETUP s = calloc(1, sizeof *s);
	if (!s)
		return NULL;
	if (Previous && Previous->plan->length == Length) {
		s->plan = Previous->plan;
		atomic_fetch_add(&s->plan->users, 1);
	} else {
		FN(plan) *p = calloc(1, sizeof *p);
		if (!p) {
			free(s);
			return NULL;
		}
		s->plan = p;
		p->length = Length;
		atomic_init(&p->users, 1);
		bool ok = FN(stage_roots)(&p->stages, (vDSP_Length)1 << log2m) && FN(circle)(&p->circle, Length)
			&& (p->shift.re = malloc(3 * Length * sizeof(REAL))) != NULL;
		if (!ok) {
			FN(DFT_DestroySetup)(s);
			return NULL;
		}
		/* shift: exp(-pi*i*k/(2N)) for DCT-II/III; im[N+k]: see dct4 below. */
		p->shift.im = p->shift.re + Length;
		for (vDSP_Length k = 0; k < Length; k++) {
			p->shift.re[k] = (REAL)cos(M_PI * (double)k / (2.0 * (double)Length));
			p->shift.im[k] = (REAL)-sin(M_PI * (double)k / (2.0 * (double)Length));
		}
		for (vDSP_Length k = 0; k < Length / 2; k++) {
			const double angle = M_PI * (4.0 * (double)k + 0.5) / (4.0 * (double)Length);
			p->shift.im[Length + 2 * k] = (REAL)cos(angle);
			p->shift.im[Length + 2 * k + 1] = (REAL)-sin(angle);
		}
	}
	s->factor = factor;
	s->log2m = log2m;
	s->kind = kind;
	s->direction = direction;
	return s;
}
DFT_SETUP FN(DFT_zop_CreateSetup)(DFT_SETUP Previous, vDSP_Length Length, vDSP_DFT_Direction Direction)
{ return FN(dft_create)(Previous, Length, 3, FN(kind_complex), Direction); }
DFT_SETUP FN(DFT_zrop_CreateSetup)(DFT_SETUP Previous, vDSP_Length Length, vDSP_DFT_Direction Direction)
{ return FN(dft_create)(Previous, Length, 4, FN(kind_real), Direction); }

static void FN(dft_run)(const struct DFT_STRUCT *s, vDSP_Length halve, const REAL *Ir, const REAL *Ii, vDSP_Stride Is, REAL *Or, REAL *Oi, vDSP_Stride Os, int direction)
{
	FN(mixed)(&s->plan->stages, &s->plan->circle, (vDSP_Length)1 << halve, s->factor, s->log2m - halve, Ir, Ii, Is, Or, Oi, Os, direction);
}
void FN(DFT_Execute)(const struct DFT_STRUCT *Setup, const REAL *Ir, const REAL *Ii, REAL *Or, REAL *Oi)
{
	if (Setup->kind != FN(kind_real)) {
		FN(dft_run)(Setup, 0, Ir, Ii, 1, Or, Oi, 1, Setup->direction);
		return;
	}
	const vDSP_Length half = Setup->plan->length / 2;
	const FN(roots) *w = &Setup->plan->circle;
	if (Setup->direction >= 0) {
		FN(dft_run)(Setup, 1, Ir, Ii, 1, Or, Oi, 1, Setup->direction);
		FN(unpack)(w->re, w->im, 1, Or, Oi, 1, half, Setup->direction);
	} else {
		memmove(Or, Ir, half * sizeof(REAL));
		memmove(Oi, Ii, half * sizeof(REAL));
		FN(unpack)(w->re, w->im, 1, Or, Oi, 1, half, Setup->direction);
		FN(dft_run)(Setup, 1, Or, Oi, 1, Or, Oi, 1, Setup->direction);
	}
}

#undef A_
#undef B_
#undef C_
#undef D_
#undef E_
#undef V
#undef W
#undef Z
#undef LOOP
#undef REASSOCIATE
#undef RE
#undef IM
#undef MAP1
#undef MAP2
#undef MAP3
#undef MAP4
#undef MAPVVS
#undef MAPVSV
#undef MAPVSS
#undef MAPVS
#undef RAMP
#undef SUM
#undef EXTREME
#undef WINDOW
#undef KINDEX
#undef CV
#undef ADD
#undef SUB
#undef MUL
#undef CONJ
#undef GET
#undef PUT
#undef ZMAT
#undef FIX
#undef FLT
#undef ELEMENTS
#undef FFT_FAMILY
#undef FFT_ODD
