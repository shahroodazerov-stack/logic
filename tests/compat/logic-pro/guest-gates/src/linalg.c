/* LINK: Accelerate */
/* BLAS is compared with triple loops; LAPACK results are checked by
 * substituting them back into the problem they claim to solve. */
#include "check.h"
#include <stdlib.h>
#include <Accelerate/Accelerate.h>

enum { N = 9 };
static double noise(int i) { return sin(i * 12.9898 + 1) * 3.1; }

static void level1(void)
{
	float x[6] = {1, -2, 3, -4, 5, -6}, y[6] = {2, 2, 2, 1, 1, 1}; double dx[3] = {3, 0, 4};
	CHECK_NEAR(cblas_sdot(3, x, 2, y, 1), 2 * (1 + 3 + 5), 1e-6); CHECK_NEAR(cblas_dsdot(3, x, 1, y, 1), 4, 0); CHECK_NEAR(cblas_dnrm2(3, dx, 1), 5, 1e-15); CHECK_NEAR(cblas_sasum(6, x, 1), 21, 1e-6);
	CHECK_EQ(cblas_isamax(6, x, 1), 5); CHECK_EQ(cblas_isamax(3, x, 2), 2);
	cblas_saxpy(6, 2, x, 1, y, 1); CHECK(y[0] == 4 && y[5] == -11); cblas_sscal(3, 10, y, 2); CHECK(y[0] == 40 && y[1] == -2); cblas_sswap(6, x, 1, y, 1); CHECK(x[0] == 40 && y[0] == 1);
	/* negative increments start from the far end */
	float a[3] = {1, 2, 3}, b[3] = {0}; cblas_scopy(3, a, -1, b, 1); CHECK(b[0] == 3 && b[2] == 1);
	float c, s, p = 3, q = 4; cblas_srotg(&p, &q, &c, &s); CHECK_NEAR(p, 5, 1e-6); CHECK_NEAR(c, 0.6, 1e-6); CHECK_NEAR(s, 0.8, 1e-6);
	float cz[4] = {1, 2, 3, -1}, cw[4] = {0, 1, 2, 2}, r[2]; cblas_cdotu_sub(2, cz, 1, cw, 1, r); CHECK(r[0] == 6 && r[1] == 5); cblas_cdotc_sub(2, cz, 1, cw, 1, r); CHECK(r[0] == 6 && r[1] == 9);
	const float two = 2; float set[4] = {0}; catlas_sset(2, two, set, 2); CHECK(set[0] == 2 && set[1] == 0 && set[2] == 2); catlas_saxpby(3, 2, a, 1, 3, b, 1); CHECK(b[0] == 11 && b[1] == 10 && b[2] == 9);
}
static void matrix_products(void)
{
	double a[N * N], b[N * N], c[N * N], want[N * N];
	for (int layout = CblasRowMajor; layout <= CblasColMajor; layout++) for (int ta = CblasNoTrans; ta <= CblasTrans; ta++) for (int tb = CblasNoTrans; tb <= CblasTrans; tb++) {
		const int m = 4, n = 5, k = 3;
		for (int i = 0; i < N * N; i++) { a[i] = noise(i); b[i] = noise(i + 100); c[i] = want[i] = noise(i + 200); }
#define E(p, i, j) p[layout == CblasRowMajor ? (i) * N + (j) : (j) * N + (i)]
		for (int i = 0; i < m; i++) for (int j = 0; j < n; j++) { double t = 0; for (int l = 0; l < k; l++) t += (ta == CblasNoTrans ? E(a, i, l) : E(a, l, i)) * (tb == CblasNoTrans ? E(b, l, j) : E(b, j, l)); E(want, i, j) = 1.5 * t - 0.5 * E(want, i, j); }
		cblas_dgemm(layout, ta, tb, m, n, k, 1.5, a, N, b, N, -0.5, c, N); for (int i = 0; i < N * N; i++) CHECK_NEAR(c[i], want[i], 1e-12);
		float fa[N * N], fx[2 * N], fy[N]; for (int i = 0; i < N * N; i++) fa[i] = (float)a[i]; for (int i = 0; i < N; i++) { fx[2 * i] = (float)noise(i); fy[i] = 1; }
		cblas_sgemv(layout, ta, m, n, 2, fa, N, fx, 2, 1, fy, 1); const int rows = ta == CblasNoTrans ? m : n, cols = ta == CblasNoTrans ? n : m;
		for (int i = 0; i < rows; i++) { double t = 1; for (int j = 0; j < cols; j++) t += 2.0 * (ta == CblasNoTrans ? E(fa, i, j) : E(fa, j, i)) * fx[2 * j]; CHECK_NEAR(fy[i], t, 1e-4); }
		CHECK(fy[rows] == 1);
	}
	/* triangular solve undoes triangular multiply */
	double t[N * N], x[N * N], saved[N * N]; for (int i = 0; i < N * N; i++) { t[i] = i % (N + 1) ? noise(i) / 9 : 2; x[i] = saved[i] = noise(i + 7); }
	cblas_dtrmm(CblasRowMajor, CblasLeft, CblasLower, CblasTrans, CblasNonUnit, N, N, 1, t, N, x, N); cblas_dtrsm(CblasRowMajor, CblasLeft, CblasLower, CblasTrans, CblasNonUnit, N, N, 1, t, N, x, N); for (int i = 0; i < N * N; i++) CHECK_NEAR(x[i], saved[i], 1e-9);
}
static int error_position; static void on_error(const char *f, const char *p, const int *pos, const int *value) { (void)f; (void)p; (void)value; error_position = *pos; }
static void argument_errors(void)
{
	double a[4] = {0}; SetBLASParamErrorProc(on_error); cblas_dgemm((enum CBLAS_LAYOUT)7, CblasNoTrans, CblasNoTrans, 1, 1, 1, 1, a, 1, a, 1, 0, a, 1); CHECK_EQ(error_position, 1);
	cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, 2, 1, 1, 1, a, 1, a, 1, 0, a, 2); CHECK_EQ(error_position, 8); SetBLASParamErrorProc(NULL);
}
static void solvers(void)
{
	__CLPK_integer n = N, one = 1, info = -1, pivots[N]; double a[N * N], lu[N * N], b[N], x[N];
	for (int i = 0; i < N * N; i++) lu[i] = a[i] = noise(i); for (int i = 0; i < N; i++) x[i] = b[i] = noise(i + 50);
	dgesv_(&n, &one, lu, &n, pivots, x, &n, &info); CHECK_EQ(info, 0);
	for (int i = 0; i < N; i++) { double t = 0; for (int j = 0; j < N; j++) t += a[j * N + i] * x[j]; CHECK_NEAR(t, b[i], 1e-10); }
	memset(lu, 0, sizeof lu); dgesv_(&n, &one, lu, &n, pivots, x, &n, &info); CHECK(info > 0, "singular matrix must be reported");
	/* symmetric eigenproblem: A v = w v with orthonormal v */
	double s[N * N], v[N * N], w[N], work[200]; __CLPK_integer lwork = 200; for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) v[i * N + j] = s[i * N + j] = a[i * N + j] + a[j * N + i];
	dsyev_("V", "U", &n, v, &n, w, work, &lwork, &info); CHECK_EQ(info, 0);
	for (int k = 0; k < N; k++) for (int i = 0; i < N; i++) { double t = 0, dot = 0; for (int j = 0; j < N; j++) { t += s[j * N + i] * v[k * N + j]; dot += v[k * N + j] * v[i * N + j]; } CHECK_NEAR(t, w[k] * v[k * N + i], 1e-10); CHECK_NEAR(dot, i == k, 1e-12); }
	/* SVD reconstruction in single precision */
	float g[N * N], keep[N * N], sv[N], u[N * N], vt[N * N], fw[200]; for (int i = 0; i < N * N; i++) g[i] = keep[i] = (float)a[i];
	sgesvd_("A", "A", &n, &n, g, &n, sv, u, &n, vt, &n, fw, &lwork, &info); CHECK_EQ(info, 0);
	for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) { double t = 0; for (int k = 0; k < N; k++) t += (double)u[k * N + i] * sv[k] * vt[j * N + k]; CHECK_NEAR(t, keep[j * N + i], 2e-5); }
}
int main(void) { CASE(level1); CASE(matrix_products); CASE(argument_errors); CASE(solvers); return CHECK_DONE(); }
