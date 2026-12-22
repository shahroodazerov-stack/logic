/* Expected values are direct evaluations of the published definitions in
 * double precision, deliberately written without any fast algorithm. */
enum { FN(LEN) = 23 };
#define LEN FN(LEN)
#define TOL(x) (EPS * (1 + fabs((double)(x))))
#define EACH for (long n = 0; n < LEN; n++)
static REAL FN(a)[3 * LEN], FN(b)[3 * LEN], FN(c)[3 * LEN], FN(d)[3 * LEN], FN(o)[3 * LEN], FN(p)[3 * LEN];
#define a FN(a)
#define b FN(b)
#define c FN(c)
#define d FN(d)
#define o FN(o)
#define p FN(p)
static void FN(fill)(void)
{
	for (int i = 0; i < 3 * LEN; i++) {
		a[i] = (REAL)(3.7 * sin(i * 1.3 + 0.2));
		b[i] = (REAL)(2.1 * cos(i * 0.7) + (i & 1 ? 2.5 : -2.5));
		c[i] = (REAL)(1.9 * sin(i * 0.31 + 1));
		d[i] = (REAL)(0.8 * cos(i * 2.3) - 0.1);
		o[i] = p[i] = 77;
	}
}
#define A a[2 * n]
#define B b[3 * n]
#define Cc c[n]
#define Dd d[2 * n]
/* The untouched gaps between strided outputs must survive. */
#define EXPECT(stride, expr) EACH { double want = (expr); CHECK_NEAR(o[(stride) * n], want, TOL(want)); if ((stride) > 1) CHECK(o[(stride) * n + 1] == 77); }

static void FN(elementwise)(void)
{
	const REAL s = (REAL)1.37, t = (REAL)-0.6, lo = (REAL)-1.1, hi = (REAL)1.6;
#define T1(name, expr) FN(fill)(); V(name)(a, 2, o, 2, LEN); EXPECT(2, expr)
#define T2(name, expr) FN(fill)(); V(name)(a, 2, b, 3, o, 2, LEN); EXPECT(2, expr)
#define T2R(name, expr) FN(fill)(); V(name)(b, 3, a, 2, o, 2, LEN); EXPECT(2, expr)
#define T3(name, expr) FN(fill)(); V(name)(a, 2, b, 3, c, 1, o, 2, LEN); EXPECT(2, expr)
#define T4(name, expr) FN(fill)(); V(name)(a, 2, b, 3, c, 1, d, 2, o, 2, LEN); EXPECT(2, expr)
#define TS(name, k, expr) FN(fill)(); V(name)(a, 2, &k, o, 2, LEN); EXPECT(2, expr)
	T1(vDSP_vabs, fabs(A)) T1(vDSP_vneg, -A) T1(vDSP_vnabs, -fabs(A)) T1(vDSP_vsq, (double)A * A)
	T1(vDSP_vssq, A < 0 ? -(double)A * A : (double)A * A) T1(vDSP_vfrac, A - trunc(A))
	T2(vDSP_vadd, (double)A + B) T2(vDSP_vmul, (double)A * B) T2(vDSP_vmax, fmax(A, B)) T2(vDSP_vmin, fmin(A, B))
	T2(vDSP_vmaxmg, fmax(fabs(A), fabs(B))) T2(vDSP_vminmg, fmin(fabs(A), fabs(B))) T2(vDSP_vdist, hypot(A, B))
	T2R(vDSP_vsub, (double)A - B) T2R(vDSP_vdiv, (double)A / B)
	T3(vDSP_vam, ((double)A + B) * Cc) T3(vDSP_vsbm, ((double)A - B) * Cc)
	T3(vDSP_vma, (double)A * B + Cc) T3(vDSP_vmsb, (double)A * B - Cc)
	T3(vDSP_venvlp, Cc > A || Cc < B ? Cc : 0)
	T4(vDSP_vaam, ((double)A + B) * ((double)Cc + Dd)) T4(vDSP_vsbsbm, ((double)A - B) * ((double)Cc - Dd))
	T4(vDSP_vasbm, ((double)A + B) * ((double)Cc - Dd)) T4(vDSP_vmma, (double)A * B + (double)Cc * Dd)
	T4(vDSP_vmmsb, (double)A * B - (double)Cc * Dd) T4(vDSP_vpythg, hypot((double)A - Cc, (double)B - Dd))
	FN(fill)(); V(vDSP_vasm)(a, 2, b, 3, &s, o, 2, LEN); EXPECT(2, ((double)A + B) * s)
	FN(fill)(); V(vDSP_vsbsm)(a, 2, b, 3, &s, o, 2, LEN); EXPECT(2, ((double)A - B) * s)
	FN(fill)(); V(vDSP_vmsa)(a, 2, b, 3, &s, o, 2, LEN); EXPECT(2, (double)A * B + s)
	FN(fill)(); V(vDSP_vintb)(a, 2, b, 3, &s, o, 2, LEN); EXPECT(2, A + s * ((double)B - A))
	FN(fill)(); V(vDSP_vsma)(a, 2, &s, c, 1, o, 2, LEN); EXPECT(2, (double)A * s + Cc)
	FN(fill)(); V(vDSP_vsmsb)(a, 2, &s, c, 1, o, 2, LEN); EXPECT(2, (double)A * s - Cc)
	FN(fill)(); V(vDSP_vsmsa)(a, 2, &s, &t, o, 2, LEN); EXPECT(2, (double)A * s + t)
	FN(fill)(); V(vDSP_vsmsma)(a, 2, &s, c, 1, &t, o, 2, LEN); EXPECT(2, (double)A * s + (double)Cc * t)
	TS(vDSP_vsadd, s, (double)A + s) TS(vDSP_vsmul, s, (double)A * s) TS(vDSP_vsdiv, s, (double)A / s)
	TS(vDSP_vthr, t, A >= t ? A : t) TS(vDSP_vthres, t, A >= t ? A : 0) TS(vDSP_vavlin, s, (77.0 * s + A) / (s + 1.0))
	FN(fill)(); V(vDSP_svdiv)(&s, a, 2, o, 2, LEN); EXPECT(2, (double)s / A)
	FN(fill)(); V(vDSP_vclip)(a, 2, &lo, &hi, o, 2, LEN); EXPECT(2, fmin(fmax(A, lo), hi))
	FN(fill)(); V(vDSP_viclip)(a, 2, &lo, &hi, o, 2, LEN); EXPECT(2, A <= lo || A >= hi ? A : A < 0 ? lo : hi)
	FN(fill)(); V(vDSP_vlim)(a, 2, &lo, &hi, o, 2, LEN); EXPECT(2, A >= lo ? hi : -hi)
	FN(fill)(); V(vDSP_vthrsc)(a, 2, &lo, &hi, o, 2, LEN); EXPECT(2, A >= lo ? hi : -hi)
	vDSP_Length low, high, want_low = 0, want_high = 0;
	FN(fill)(); V(vDSP_vclipc)(a, 2, &lo, &hi, o, 2, LEN, &low, &high); EXPECT(2, fmin(fmax(A, lo), hi))
	EACH { want_low += A < lo; want_high += A > hi; }
	CHECK_EQ(low, want_low); CHECK_EQ(high, want_high);
	FN(fill)(); EACH a[2 * n] = (REAL)fabs(A); V(vDSP_vdbcon)(a, 2, &s, o, 2, LEN, 1); EXPECT(2, 20 * log10((double)A / s))
	V(vDSP_vdbcon)(a, 2, &s, o, 2, LEN, 0); EXPECT(2, 10 * log10((double)A / s))
	FN(fill)(); V(vDSP_vaddsub)(a, 2, b, 3, o, 2, p, 1, LEN); EXPECT(2, (double)A + B) EACH CHECK_NEAR(p[n], (double)B - A, TOL(B));
	/* negative stride walks backwards; output may alias input */
	FN(fill)(); V(vDSP_vneg)(a + LEN - 1, -1, o, 1, LEN); EXPECT(1, -a[LEN - 1 - n])
	memcpy(o, a, sizeof a); V(vDSP_vadd)(o, 1, o, 1, o, 1, LEN); EXPECT(1, 2.0 * a[n])
	FN(fill)(); V(vDSP_vadd)(a, 1, b, 1, o, 1, 0); CHECK(o[0] == 77, "zero length wrote output");
}

static void FN(generators)(void)
{
	const REAL s = (REAL)0.25, t = (REAL)3.5;
	FN(fill)(); V(vDSP_vclr)(o, 2, LEN); EXPECT(2, 0)
	V(vDSP_vfill)(&t, o, 2, LEN); EXPECT(2, 3.5)
	V(vDSP_vramp)(&t, &s, o, 2, LEN); EXPECT(2, 3.5 + 0.25 * n)
	V(vDSP_vgen)(&s, &t, o, 2, LEN); EXPECT(2, 0.25 + 3.25 * n / (LEN - 1))
	V(vDSP_vtmerg)(a, 2, b, 3, o, 2, LEN); EXPECT(2, A + ((double)B - A) * n / (LEN - 1))
	FN(fill)(); memcpy(o, a, sizeof a); V(vDSP_vrvrs)(o, 1, LEN); EXPECT(1, a[LEN - 1 - n])
	V(vDSP_vswap)(o, 1, a, 1, LEN); EACH CHECK(o[n] == (REAL)(3.7 * sin(n * 1.3 + 0.2)) && a[LEN - 1 - n] == o[n]);
	const REAL gate[6] = {0, 1, 0, -2, 3, 0}, five[6] = {10, 11, 12, 13, 14, 15};
	FN(fill)(); V(vDSP_vcmprs)(five, 1, gate, 1, o, 1, 6); CHECK(o[0] == 11 && o[1] == 13 && o[2] == 14 && o[3] == 77);
	const REAL where[3] = {(REAL)4.9, 0, (REAL)2.2}; V(vDSP_vindex)(five, where, 1, o, 1, 3); CHECK(o[0] == 14 && o[1] == 10 && o[2] == 12);
	const vDSP_Length one_based[3] = {6, 1, 3}; V(vDSP_vgathr)(five, one_based, 1, o, 1, 3); CHECK(o[0] == 15 && o[1] == 10 && o[2] == 12);
	const REAL *pointers[4] = {five + 3, 0, five + 1, 0}; V(vDSP_vgathra)(pointers, 2, o, 1, 2); CHECK(o[0] == 13 && o[1] == 11);
	const REAL knots[3] = {2, 6, 4}, at[3] = {1, 5, 9};
	V(vDSP_vgenp)(knots, 1, at, 1, o, 1, 12, 3);
	const REAL shape[12] = {2, 2, 3, 4, 5, 6, 5.5, 5, 4.5, 4, 4, 4}; for (int n = 0; n < 12; n++) CHECK_NEAR(o[n], shape[n], EPS * 8);
	const REAL position[4] = {0, (REAL)1.25, (REAL)3.5, 5}; V(vDSP_vlint)(five, position, 1, o, 1, 4, 6); for (int n = 0; n < 4; n++) CHECK_NEAR(o[n], 10 + position[n], EPS * 20);
	const REAL squares[6] = {0, 1, 4, 9, 16, 25}; const REAL q[4] = {(REAL)0.5, (REAL)1.5, (REAL)3.25, (REAL)4.75};
	V(vDSP_vqint)(squares, q, 1, o, 1, 4, 6); for (int n = 0; n < 4; n++) CHECK_NEAR(o[n], q[n] * q[n], EPS * 30);
	const REAL poly[4] = {2, -1, 0, 5}; FN(fill)(); V(vDSP_vpoly)(poly, 1, a, 2, o, 2, LEN, 3); EXPECT(2, 2.0 * A * A * A - (double)A * A + 5)
	const REAL s1 = 2, s2 = 1, table[4] = {0, 10, 40, 90}, in[5] = {-3, 0, (REAL)0.25, (REAL)0.75, 9};
	V(vDSP_vtabi)(in, 1, &s1, &s2, table, 4, o, 1, 5); CHECK(o[0] == 0 && o[1] == 10 && o[2] == 25 && o[3] == 65 && o[4] == 90);
	FN(fill)(); memcpy(o, a, sizeof a); V(vDSP_vsort)(o, LEN, 1); for (int n = 1; n < LEN; n++) CHECK(o[n - 1] <= o[n]);
	V(vDSP_vsort)(o, LEN, -1); for (int n = 1; n < LEN; n++) CHECK(o[n - 1] >= o[n]);
	vDSP_Length order[LEN]; long total = 0;
	for (int dir = 1; dir >= -1; dir -= 2) {
		EACH order[n] = n;
		V(vDSP_vsorti)(a, order, NULL, LEN, dir); total = 0;
		EACH { total += order[n]; if (n) CHECK(dir > 0 ? a[order[n - 1]] <= a[order[n]] : a[order[n - 1]] >= a[order[n]]); }
		CHECK_EQ(total, LEN * (LEN - 1) / 2);
	}
	REAL start = 1; const REAL step = (REAL)0.5;
	FN(fill)(); V(vDSP_vrampmul)(a, 2, &start, &step, o, 2, LEN); EXPECT(2, A * (1 + 0.5 * n)) CHECK_NEAR(start, 1 + 0.5 * LEN, EPS * 20);
	start = 1; FN(fill)(); V(vDSP_vrampmuladd)(a, 2, &start, &step, o, 2, LEN); EXPECT(2, 77 + A * (1 + 0.5 * n))
	start = 1; FN(fill)(); V(vDSP_vrampmul2)(a, b, 2, &start, &step, o, p, 2, LEN); EXPECT(2, A * (1 + 0.5 * n)) EACH CHECK_NEAR(p[2 * n], b[2 * n] * (1 + 0.5 * n), 80 * EPS);
	start = 1; FN(fill)(); V(vDSP_vrampmuladd2)(a, b, 2, &start, &step, o, p, 2, LEN); EXPECT(2, 77 + A * (1 + 0.5 * n)) EACH CHECK_NEAR(p[2 * n], 77 + b[2 * n] * (1 + 0.5 * n), 200 * EPS);
}

static void FN(integration)(void)
{
	const REAL h = (REAL)0.1; double sum = 0;
	FN(fill)(); V(vDSP_vrsum)(a, 2, &h, o, 1, LEN); EACH { if (n) sum += (double)A * h; CHECK_NEAR(o[n], sum, 40 * EPS); }
	sum = 0; V(vDSP_vtrapz)(a, 2, &h, o, 1, LEN); EACH { if (n) sum += ((double)a[2 * n - 2] + A) * h / 2; CHECK_NEAR(o[n], sum, 40 * EPS); }
	/* Simpson's rule is exact for cubics on even samples. */
	for (int n = 0; n < 11; n++) a[n] = (REAL)(n * h * n * h * n * h);
	V(vDSP_vsimps)(a, 1, &h, o, 1, 11); for (int n = 0; n < 11; n += 2) CHECK_NEAR(o[n], pow(n * 0.1, 4) / 4, 4 * EPS);
	CHECK_NEAR(o[1], (a[0] + a[1]) * 0.05, EPS);
	FN(fill)(); V(vDSP_vswsum)(a, 1, o, 1, LEN, 5); EACH CHECK_NEAR(o[n], (double)a[n] + a[n + 1] + a[n + 2] + a[n + 3] + a[n + 4], 40 * EPS);
	V(vDSP_vswmax)(a, 1, o, 1, LEN, 3); EACH CHECK(o[n] == (REAL)fmax(a[n], fmax(a[n + 1], a[n + 2])));
}

static void FN(reductions)(void)
{
	double sum = 0, sq = 0, mag = 0, sgn = 0, dot = 0, dist = 0; REAL r, r2; vDSP_Length i, count;
	double mx = -1e9, mn = 1e9, mxm = -1, mnm = 1e9; long imx = 0, imn = 0, imxm = 0, imnm = 0;
	FN(fill)();
	EACH { double v = A; sum += v; sq += v * v; mag += fabs(v); sgn += v * fabs(v); dot += v * B; dist += (v - B) * (v - B);
		if (v > mx) mx = v, imx = n; if (v < mn) mn = v, imn = n; if (fabs(v) > mxm) mxm = fabs(v), imxm = n; if (fabs(v) < mnm) mnm = fabs(v), imnm = n; }
#define R(name, want) V(name)(a, 2, &r, LEN); CHECK_NEAR(r, want, 16 * TOL(want))
	R(vDSP_sve, sum); R(vDSP_svesq, sq); R(vDSP_svemg, mag); R(vDSP_svs, sgn); R(vDSP_meanv, sum / LEN); R(vDSP_meamgv, mag / LEN);
	R(vDSP_measqv, sq / LEN); R(vDSP_mvessq, sgn / LEN); R(vDSP_rmsqv, sqrt(sq / LEN)); R(vDSP_maxv, mx); R(vDSP_minv, mn); R(vDSP_maxmgv, mxm); R(vDSP_minmgv, mnm);
#define I(name, want, at) V(name)(a, 2, &r, &i, LEN); CHECK(r == (REAL)(want)); CHECK_EQ(i, 2 * (at))
	I(vDSP_maxvi, mx, imx); I(vDSP_minvi, mn, imn); I(vDSP_maxmgvi, mxm, imxm); I(vDSP_minmgvi, mnm, imnm);
	V(vDSP_sve_svesq)(a, 2, &r, &r2, LEN); CHECK_NEAR(r, sum, 16 * TOL(sum)); CHECK_NEAR(r2, sq, 16 * TOL(sq));
	V(vDSP_dotpr)(a, 2, b, 3, &r, LEN); CHECK_NEAR(r, dot, 40 * TOL(dot));
	V(vDSP_dotpr2)(a, 2, a, 2, b, 3, &r, &r2, LEN); CHECK_NEAR(r, dot, 40 * TOL(dot)); CHECK(r == r2);
	V(vDSP_distancesq)(a, 2, b, 3, &r, LEN); CHECK_NEAR(r, dist, 40 * TOL(dist));
	V(vDSP_maxv)(a, 1, &r, 0); CHECK(r == -INFINITY); V(vDSP_minv)(a, 1, &r, 0); CHECK(r == INFINITY); V(vDSP_sve)(a, 1, &r, 0); CHECK(r == 0);
	const REAL wave[8] = {1, 2, -1, -2, 3, 4, -5, 6};
	V(vDSP_nzcros)(wave, 1, 2, &i, &count, 8); CHECK_EQ(i, 4); CHECK_EQ(count, 2);
	V(vDSP_nzcros)(wave, 1, 9, &i, &count, 8); CHECK_EQ(i, 0); CHECK_EQ(count, 4);
	V(vDSP_normalize)(a, 2, o, 2, &r, &r2, LEN); double sd = sqrt(sq / LEN - sum / LEN * sum / LEN);
	CHECK_NEAR(r, sum / LEN, 8 * EPS); CHECK_NEAR(r2, sd, 32 * EPS); EACH CHECK_NEAR(o[2 * n], (A - sum / LEN) / sd, 32 * EPS);
	V(vDSP_normalize)(a, 2, NULL, 1, &r, &r2, LEN); CHECK_NEAR(r2, sd, 32 * EPS);
}

static void FN(filters)(void)
{
	FN(fill)();
	V(vDSP_conv)(a, 1, d, 2, o, 1, LEN, 7); EACH { double w = 0; for (int k = 0; k < 7; k++) w += (double)a[n + k] * d[2 * k]; CHECK_NEAR(o[n], w, 60 * EPS); }
	V(vDSP_conv)(a, 1, d + 6, -1, o, 1, LEN, 7); EACH { double w = 0; for (int k = 0; k < 7; k++) w += (double)a[n + k] * d[6 - k]; CHECK_NEAR(o[n], w, 60 * EPS); }
	V(vDSP_desamp)(a, 4, d, o, 10, 6); for (int n = 0; n < 10; n++) { double w = 0; for (int k = 0; k < 6; k++) w += (double)a[4 * n + k] * d[k]; CHECK_NEAR(o[n], w, 60 * EPS); }
	SPLIT za = {a, b}, zo = {o, p}; V(vDSP_zrdesamp)(&za, 4, d, &zo, 10, 6);
	for (int n = 0; n < 10; n++) { double w = 0; for (int k = 0; k < 6; k++) w += (double)b[4 * n + k] * d[k]; CHECK_NEAR(p[n], w, 60 * EPS); }
	const REAL k[5] = {(REAL)0.3, (REAL)0.2, (REAL)-0.1, (REAL)-0.4, (REAL)0.25}; FN(fill)(); o[0] = 1; o[1] = 2; V(vDSP_deq22)(a, 1, k, o, 1, LEN);
	double y1 = 2, y2 = 1; for (int n = 2; n < LEN + 2; n++) { double y = (double)a[n] * k[0] + (double)a[n - 1] * k[1] + (double)a[n - 2] * k[2] - y1 * k[3] - y2 * k[4]; CHECK_NEAR(o[n], y, 40 * EPS); y2 = y1; y1 = y; }
	/* Cascade: split blocks must equal one pass and an explicit recurrence. */
	const double cf[10] = {0.2, 0.3, 0.1, -0.5, 0.25, 0.7, -0.2, 0.05, 0.3, -0.1}; double sig[3][LEN + 2] = {{0}};
	EACH sig[0][n + 2] = a[n];
	for (int m = 0; m < 2; m++) EACH sig[m + 1][n + 2] = cf[5 * m] * sig[m][n + 2] + cf[5 * m + 1] * sig[m][n + 1] + cf[5 * m + 2] * sig[m][n] - cf[5 * m + 3] * sig[m + 1][n + 1] - cf[5 * m + 4] * sig[m + 1][n];
	REAL delay[6] = {0}; V2(vDSP_biquad_Setup) bq = V(vDSP_biquad_CreateSetup)(cf, 2); CHECK(bq != NULL);
	V(vDSP_biquad)(bq, delay, a, 1, o, 1, 9); V(vDSP_biquad)(bq, delay, a + 9, 1, o + 9, 1, LEN - 9);
	EACH CHECK_NEAR(o[n], sig[2][n + 2], 40 * EPS); V(vDSP_biquad_DestroySetup)(bq);
	/* Two channels; coefficients vary fastest by channel within a section. */
	double mc[20]; for (int m = 0; m < 2; m++) for (int i = 0; i < 5; i++) { mc[10 * m + i] = cf[5 * m + i]; mc[10 * m + 5 + i] = i == 0 ? m + 2 : 0; }
	V2(vDSP_biquadm_Setup) bm = V(vDSP_biquadm_CreateSetup)(mc, 2, 2), copy = V(vDSP_biquadm_CreateSetup)(mc, 2, 2); CHECK(bm && copy);
	const REAL *in[2] = {a, b}; REAL *out[2] = {o, p}; FN(fill)(); V(vDSP_biquadm)(bm, in, 1, out, 1, 9);
	V(vDSP_biquadm_CopyState)(copy, bm); in[0] += 9; in[1] += 9; out[0] += 9; out[1] += 9; V(vDSP_biquadm)(copy, in, 1, out, 1, LEN - 9);
	EACH { CHECK_NEAR(o[n], sig[2][n + 2], 40 * EPS); CHECK_NEAR(p[n], 6.0 * b[n], 40 * EPS); }
	V(vDSP_biquadm_ResetState)(copy); in[0] = a; in[1] = b; out[0] = o; out[1] = p; V(vDSP_biquadm)(copy, in, 1, out, 1, LEN); EACH CHECK_NEAR(o[n], sig[2][n + 2], 40 * EPS);
	V(vDSP_biquadm_DestroySetup)(bm); V(vDSP_biquadm_DestroySetup)(copy);
	/* Levinson: verify the normal equations rather than the recursion. */
	const REAL r[5] = {4, 2, 1, (REAL)0.5, (REAL)0.2}, rhs[5] = {1, 0, 3, -1, 2}; REAL f[5], e[5]; int error = -1;
	V(vDSP_wiener)(5, r, rhs, f, e, 0, &error); CHECK_EQ(error, 0);
	for (int i = 0; i < 5; i++) { double w = 0; for (int j = 0; j < 5; j++) w += (double)r[i > j ? i - j : j - i] * f[j]; CHECK_NEAR(w, rhs[i], 60 * EPS); }
	const REAL zero[2] = {0, 0}; V(vDSP_wiener)(2, zero, rhs, f, e, 0, &error); CHECK(error != 0);
	const REAL pi2 = (REAL)(2 * M_PI / 16); (void)pi2; REAL w[16];
	V(vDSP_hann_window)(w, 16, vDSP_HANN_DENORM); for (int n = 0; n < 16; n++) CHECK_NEAR(w[n], 0.5 - 0.5 * cos(2 * M_PI * n / 16), 2 * EPS);
	V(vDSP_hamm_window)(w, 16, 0); for (int n = 0; n < 16; n++) CHECK_NEAR(w[n], 0.54 - 0.46 * cos(2 * M_PI * n / 16), 2 * EPS);
	w[8] = 77; V(vDSP_blkman_window)(w, 16, vDSP_HALF_WINDOW); for (int n = 0; n < 8; n++) CHECK_NEAR(w[n], 0.42 - 0.5 * cos(2 * M_PI * n / 16) + 0.08 * cos(4 * M_PI * n / 16), 2 * EPS); CHECK(w[8] == 77);
}

static void FN(matrices)(void)
{
	FN(fill)(); /* 3x4 = 3x5 * 5x4 */
	V(vDSP_mmul)(a, 1, b, 2, o, 1, 3, 4, 5); for (int m = 0; m < 3; m++) for (int n = 0; n < 4; n++) { double w = 0; for (int k = 0; k < 5; k++) w += (double)a[5 * m + k] * b[2 * (4 * k + n)]; CHECK_NEAR(o[4 * m + n], w, 80 * EPS); }
	V(vDSP_mtrans)(a, 1, o, 1, 3, 5); for (int m = 0; m < 3; m++) for (int n = 0; n < 5; n++) CHECK(o[5 * m + n] == a[3 * n + m]);
	memcpy(o, a, sizeof a); V(vDSP_mtrans)(o, 1, o, 1, 4, 4); for (int m = 0; m < 4; m++) for (int n = 0; n < 4; n++) CHECK(o[4 * m + n] == a[4 * n + m]);
	FN(fill)(); V(vDSP_mmov)(a, o, 3, 4, 5, 6); for (int n = 0; n < 4; n++) { for (int m = 0; m < 3; m++) CHECK(o[6 * n + m] == a[5 * n + m]); CHECK(o[6 * n + 3] == 77); }
	V(vDSP_f3x3)(a, 5, 6, b, o); for (int y = 0; y < 5; y++) for (int x = 0; x < 6; x++) { double w = 0; if (y && x && y < 4 && x < 5) for (int i = 0; i < 9; i++) w += (double)a[(y - 1 + i / 3) * 6 + x - 1 + i % 3] * b[i]; CHECK_NEAR(o[6 * y + x], w, 100 * EPS); }
	V(vDSP_f5x5)(a, 6, 7, b, o); double w5 = 0; for (int i = 0; i < 25; i++) w5 += (double)a[(1 + i / 5) * 7 + 2 + i % 5] * b[i]; CHECK_NEAR(o[3 * 7 + 4], w5, 200 * EPS); CHECK(o[0] == 0 && o[41] == 0);
	V(vDSP_imgfir)(a, 5, 6, b, o, 1, 3); CHECK_NEAR(o[1], (double)a[0] * b[0] + (double)a[1] * b[1] + (double)a[2] * b[2], 40 * EPS); CHECK(o[0] == 0);
	SPLIT x = {a, b}, y = {c, d}, z = {a + 20, b + 20}, out = {o, p};
	for (int kind = 0; kind < 4; kind++) {
		if (kind == 0) V(vDSP_zmmul)(&x, 1, &y, 1, &out, 1, 3, 4, 5);
		if (kind == 1) V(vDSP_zmma)(&x, 1, &y, 1, &z, 1, &out, 1, 3, 4, 5);
		if (kind == 2) V(vDSP_zmms)(&x, 1, &y, 1, &z, 1, &out, 1, 3, 4, 5);
		if (kind == 3) V(vDSP_zmsm)(&x, 1, &y, 1, &z, 1, &out, 1, 3, 4, 5);
		for (int m = 0; m < 3; m++) for (int n = 0; n < 4; n++) {
			double complex w = 0, e = a[20 + 4 * m + n] + I_ * b[20 + 4 * m + n];
			for (int k = 0; k < 5; k++) w += (a[5 * m + k] + I_ * b[5 * m + k]) * (c[4 * k + n] + I_ * d[4 * k + n]);
			w = kind == 0 ? w : kind == 1 ? w + e : kind == 2 ? w - e : e - w;
			CHECK_NEAR(o[4 * m + n], creal(w), 80 * EPS); CHECK_NEAR(p[4 * m + n], cimag(w), 80 * EPS);
		}
	}
}

static void FN(complex_vectors)(void)
{
	SPLIT x = {a, b}, y = {c, d}, u = {a + 1, c + 2}, v = {b + 1, d + 2}, w = {c + 1, a + 3}, out = {o, p};
#define X (a[2 * n] + I_ * b[2 * n])
#define Y (c[n] + I_ * d[n])
#define U (a[1 + n] + I_ * c[2 + n])
#define VV (b[1 + n] + I_ * d[2 + n])
#define WW (c[1 + n] + I_ * a[3 + n])
#define ZE(expr) EACH { double complex want = (expr); CHECK_NEAR(o[2 * n], creal(want), 60 * EPS); CHECK_NEAR(p[2 * n], cimag(want), 60 * EPS); }
	FN(fill)();
	V(vDSP_zvadd)(&x, 2, &y, 1, &out, 2, LEN); ZE(X + Y) V(vDSP_zvsub)(&x, 2, &y, 1, &out, 2, LEN); ZE(X - Y)
	V(vDSP_zvmul)(&x, 2, &y, 1, &out, 2, LEN, 1); ZE(X * Y) V(vDSP_zvmul)(&x, 2, &y, 1, &out, 2, LEN, -1); ZE(conj(X) * Y)
	V(vDSP_zvcmul)(&x, 2, &y, 1, &out, 2, LEN); ZE(conj(X) * Y)
	V(vDSP_zvma)(&x, 2, &y, 1, &u, 1, &out, 2, LEN); ZE(X * Y + U) V(vDSP_zvcma)(&x, 2, &y, 1, &u, 1, &out, 2, LEN); ZE(conj(X) * Y + U)
	V(vDSP_zvmmaa)(&x, 2, &y, 1, &u, 1, &v, 1, &w, 1, &out, 2, LEN); ZE(X * Y + U * VV + WW)
	V(vDSP_zvconj)(&x, 2, &out, 2, LEN); ZE(conj(X)) V(vDSP_zvneg)(&x, 2, &out, 2, LEN); ZE(-X) V(vDSP_zvmov)(&x, 2, &out, 2, LEN); ZE(X)
	V(vDSP_zvfill)(&y, &out, 2, LEN); ZE(c[0] + I_ * d[0]) V(vDSP_zvsma)(&x, 2, &y, &u, 1, &out, 2, LEN); ZE(X * (c[0] + I_ * d[0]) + U)
	V(vDSP_zvzsml)(&x, 2, &y, &out, 2, LEN); ZE(X * (c[0] + I_ * d[0]))
	V(vDSP_zrvadd)(&x, 2, c, 1, &out, 2, LEN); ZE(X + c[n]) V(vDSP_zrvsub)(&x, 2, c, 1, &out, 2, LEN); ZE(X - c[n]) V(vDSP_zrvmul)(&x, 2, c, 1, &out, 2, LEN); ZE(X * c[n])
	V(vDSP_zrvdiv)(&x, 2, b + 1, 2, &out, 2, LEN); ZE(X / b[2 * n + 1])
	V(vDSP_zvdiv)(&v, 1, &x, 2, &out, 2, LEN); EACH { double complex want = X / VV; CHECK_NEAR(o[2 * n], creal(want), 400 * TOL(cabs(want))); CHECK_NEAR(p[2 * n], cimag(want), 400 * TOL(cabs(want))); }
#define RV(expr) EACH CHECK_NEAR(o[n], expr, 60 * EPS);
	V(vDSP_zvabs)(&x, 2, o, 1, LEN); RV(cabs(X)) V(vDSP_zvmags)(&x, 2, o, 1, LEN); RV(creal(X * conj(X))) V(vDSP_zvphas)(&x, 2, o, 1, LEN); RV(carg(X)) V(vDSP_zvmgsa)(&x, 2, c, 1, o, 1, LEN); RV(creal(X * conj(X)) + c[n])
	double complex s0 = 0, s1 = 0, s2 = 0; EACH { s0 += X * Y; s1 += conj(X) * Y; s2 += X * c[n]; }
	V(vDSP_zdotpr)(&x, 2, &y, 1, &out, LEN); CHECK_NEAR(o[0], creal(s0), 400 * EPS); CHECK_NEAR(p[0], cimag(s0), 400 * EPS);
	V(vDSP_zidotpr)(&x, 2, &y, 1, &out, LEN); CHECK_NEAR(o[0], creal(s1), 400 * EPS); CHECK_NEAR(p[0], cimag(s1), 400 * EPS);
	V(vDSP_zrdotpr)(&x, 2, c, 1, &out, LEN); CHECK_NEAR(o[0], creal(s2), 400 * EPS); CHECK_NEAR(p[0], cimag(s2), 400 * EPS);
	V(vDSP_zconv)(&x, 1, &y, 1, &out, 1, LEN, 5); EACH { double complex t = 0; for (int k = 0; k < 5; k++) t += (a[n + k] + I_ * b[n + k]) * (c[k] + I_ * d[k]); CHECK_NEAR(o[n], creal(t), 100 * EPS); CHECK_NEAR(p[n], cimag(t), 100 * EPS); }
	EACH o[n] = p[n] = 1; V(vDSP_zaspec)(&x, o, LEN); EACH CHECK_NEAR(o[n], 1 + (double)a[n] * a[n] + (double)b[n] * b[n], 60 * EPS);
	EACH o[n] = p[n] = 1; V(vDSP_zcspec)(&x, &y, &out, LEN); EACH { double complex t = 1 + I_ + conj(a[n] + I_ * b[n]) * Y; CHECK_NEAR(o[n], creal(t), 60 * EPS); CHECK_NEAR(p[n], cimag(t), 60 * EPS); }
	V(vDSP_zcoher)(b, b + 1, &y, o, LEN); EACH { double t = creal(Y * conj(Y)) / ((double)b[n] * b[n + 1]); CHECK_NEAR(o[n], t, 100 * TOL(t)); }
	V(vDSP_ztrans)(b, &y, &out, LEN); EACH CHECK_NEAR(p[n], (double)d[n] / b[n], 60 * EPS);
	COMPLEX packed[LEN]; V(vDSP_ztoc)(&x, 1, packed, 2, LEN); EACH CHECK(packed[n].real == a[n] && packed[n].imag == b[n]);
	V(vDSP_ctoz)(packed, 2, &out, 1, LEN); EACH CHECK(o[n] == a[n] && p[n] == b[n]);
	V(vDSP_polar)(a, 2, o, 2, LEN); EACH { CHECK_NEAR(o[2 * n], hypot(a[2 * n], a[2 * n + 1]), 40 * EPS); CHECK_NEAR(o[2 * n + 1], atan2(a[2 * n + 1], a[2 * n]), 40 * EPS); }
	V(vDSP_rect)(o, 2, o, 2, LEN); for (int n = 0; n < 2 * LEN; n++) CHECK_NEAR(o[n], a[n], 40 * EPS);
}

static void FN(conversion)(void)
{
	const REAL in[4] = {(REAL)1.5, (REAL)-1.5, (REAL)100.7, (REAL)-2.5};
#define FIXT(w, type, w0, w1, w2, w3, r0, r1, r2, r3) { type q[4]; V(vDSP_vfix##w)(in, 1, q, 1, 4); CHECK(q[0] == w0 && q[1] == w1 && q[2] == w2 && q[3] == w3); V(vDSP_vfixr##w)(in, 1, q, 1, 4); CHECK(q[0] == r0 && q[1] == r1 && q[2] == r2 && q[3] == r3); \
	V(vDSP_vflt##w)(q, 1, o, 1, 4); CHECK(o[0] == r0 && o[1] == r1 && o[2] == r2); }
	FIXT(8, char, 1, -1, 100, -2, 2, -2, 101, -2) FIXT(16, short, 1, -1, 100, -2, 2, -2, 101, -2) FIXT(32, int, 1, -1, 100, -2, 2, -2, 101, -2)
	const REAL pos[3] = {(REAL)250.6, (REAL)0.4, (REAL)3.5};
#define FIXU(w, type) { type q[3]; V(vDSP_vfixu##w)(pos, 1, q, 1, 3); CHECK(q[0] == 250 && q[1] == 0 && q[2] == 3); V(vDSP_vfixru##w)(pos, 1, q, 1, 3); CHECK(q[0] == 251 && q[1] == 0 && q[2] == 4); V(vDSP_vfltu##w)(q, 1, o, 1, 3); CHECK(o[0] == 251 && o[2] == 4); }
	FIXU(8, unsigned char) FIXU(16, unsigned short) FIXU(32, unsigned int)
}

#define N_MAX 512
static void FN(dft)(const REAL *re, const REAL *im, long stride, int n, int sign, double complex *out)
{
	for (int k = 0; k < n; k++) { double complex sum = 0; for (int j = 0; j < n; j++) sum += (re[j * stride] + I_ * (im ? im[j * stride] : 0)) * cexp(-sign * 2 * M_PI * I_ * ((long)j * k % n) / n); out[k] = sum; }
}
static void FN(fft)(void)
{
	static REAL xr[4 * N_MAX], xi[4 * N_MAX], yr[4 * N_MAX], yi[4 * N_MAX]; static double complex want[N_MAX]; double tol = 2000 * EPS;
	for (int j = 0; j < 4 * N_MAX; j++) { xr[j] = (REAL)sin(j * 0.77 + j * j * 0.013); xi[j] = (REAL)cos(j * 1.9); }
	SPLIT x = {xr, xi}, y = {yr, yi}; V2(FFTSetup) setups[3]; for (int r = 0; r < 3; r++) { setups[r] = V(vDSP_create_fftsetup)(9, r); CHECK(setups[r] != NULL); }
	V2(FFTSetup) s = setups[0];
	for (int log2n = 0; log2n <= 9; log2n++) for (int sign = 1; sign >= -1; sign -= 2) for (int stride = 1; stride <= 2; stride++) {
		int n = 1 << log2n; FN(dft)(xr, xi, stride, n, sign, want); V(vDSP_fft_zop)(s, &x, stride, &y, stride, log2n, sign);
		for (int k = 0; k < n; k++) { CHECK_NEAR(yr[k * stride], creal(want[k]), tol); CHECK_NEAR(yi[k * stride], cimag(want[k]), tol); }
	}
	for (int r = 1; r < 3; r++) for (int log2n = 0; log2n <= 6; log2n++) { int n = (r == 1 ? 3 : 5) << log2n; FN(dft)(xr, xi, 1, n, -1, want); (r == 1 ? V(vDSP_fft3_zop) : V(vDSP_fft5_zop))(setups[r], &x, 1, &y, 1, log2n, -1); for (int k = 0; k < n; k++) { CHECK_NEAR(yr[k], creal(want[k]), tol); CHECK_NEAR(yi[k], cimag(want[k]), tol); } }
	/* Packed real: forward is 2*DFT; forward then inverse is 2N times the input. */
	for (int log2n = 1; log2n <= 9; log2n++) {
		int n = 1 << log2n; static REAL real[N_MAX]; for (int j = 0; j < n; j++) real[j] = (j & 1 ? xi : xr)[j / 2];
		FN(dft)(real, NULL, 1, n, 1, want); V(vDSP_fft_zrop)(s, &x, 1, &y, 1, log2n, 1);
		CHECK_NEAR(yr[0], 2 * creal(want[0]), tol); CHECK_NEAR(yi[0], 2 * creal(want[n / 2]), tol);
		for (int k = 1; k < n / 2; k++) { CHECK_NEAR(yr[k], 2 * creal(want[k]), tol); CHECK_NEAR(yi[k], 2 * cimag(want[k]), tol); }
		V(vDSP_fft_zrip)(s, &y, 1, log2n, -1); for (int j = 0; j < n / 2; j++) { CHECK_NEAR(yr[j], 2.0 * n * xr[j], tol * n); CHECK_NEAR(yi[j], 2.0 * n * xi[j], tol * n); }
	}
	V(vDSP_fftm_zop)(s, &x, 1, 64, &y, 1, 32, 5, 3, 1); for (int m = 0; m < 3; m++) { FN(dft)(xr + 64 * m, xi + 64 * m, 1, 32, 1, want); for (int k = 0; k < 32; k++) CHECK_NEAR(yr[32 * m + k], creal(want[k]), tol); }
	/* 2-D complex and packed real, 16 columns by 8 rows. */
	V(vDSP_fft2d_zop)(s, &x, 1, 0, &y, 1, 0, 4, 3, 1);
	for (int v = 0; v < 8; v++) for (int u = 0; u < 16; u++) { double complex t = 0; for (int j = 0; j < 8; j++) for (int i = 0; i < 16; i++) t += (xr[16 * j + i] + I_ * xi[16 * j + i]) * cexp(-2 * M_PI * I_ * (i * u / 16.0 + j * v / 8.0)); CHECK_NEAR(yr[16 * v + u], creal(t), tol); CHECK_NEAR(yi[16 * v + u], cimag(t), tol); }
	V(vDSP_fft2d_zrop)(s, &x, 1, 0, &y, 1, 0, 4, 3, 1); static double complex full[8][16];
	for (int v = 0; v < 8; v++) for (int u = 0; u < 16; u++) { full[v][u] = 0; for (int j = 0; j < 8; j++) for (int i = 0; i < 16; i++) full[v][u] += 2.0 * (i & 1 ? xi : xr)[8 * j + i / 2] * cexp(-2 * M_PI * I_ * (i * u / 16.0 + j * v / 8.0)); }
	for (int v = 0; v < 8; v++) for (int u = 1; u < 8; u++) { CHECK_NEAR(yr[8 * v + u], creal(full[v][u]), tol); CHECK_NEAR(yi[8 * v + u], cimag(full[v][u]), tol); }
	CHECK_NEAR(yr[0], creal(full[0][0]), tol); CHECK_NEAR(yi[0], creal(full[0][8]), tol); CHECK_NEAR(yr[8], creal(full[4][0]), tol); CHECK_NEAR(yi[8], creal(full[4][8]), tol);
	for (int v = 1; v < 4; v++) { CHECK_NEAR(yr[16 * v], creal(full[v][0]), tol); CHECK_NEAR(yr[16 * v + 8], cimag(full[v][0]), tol); CHECK_NEAR(yi[16 * v], creal(full[v][8]), tol); CHECK_NEAR(yi[16 * v + 8], cimag(full[v][8]), tol); }
	V(vDSP_fft2d_zrip)(s, &y, 1, 0, 4, 3, -1); for (int j = 0; j < 64; j++) { CHECK_NEAR(yr[j], 256.0 * xr[j], tol * 256); CHECK_NEAR(yi[j], 256.0 * xi[j], tol * 256); }
	for (int r = 0; r < 3; r++) V(vDSP_destroy_fftsetup)(setups[r]); V(vDSP_destroy_fftsetup)(NULL); CHECK(V(vDSP_create_fftsetup)(4, 9) == NULL);

	const int lengths[] = {8, 24, 40, 120, 256, 480};
	for (int l = 0; l < 6; l++) for (int sign = 1; sign >= -1; sign -= 2) {
		int n = lengths[l]; V2(vDSP_DFT_Setup) z = V(vDSP_DFT_zop_CreateSetup)(NULL, n, sign), again = V(vDSP_DFT_zop_CreateSetup)(z, n, -sign); CHECK(z && again); V(vDSP_DFT_DestroySetup)(again);
		FN(dft)(xr, xi, 1, n, sign, want); V(vDSP_DFT_Execute)(z, xr, xi, yr, yi); for (int k = 0; k < n; k++) { CHECK_NEAR(yr[k], creal(want[k]), tol); CHECK_NEAR(yi[k], cimag(want[k]), tol); }
		memcpy(yr, xr, n * sizeof *yr); memcpy(yi, xi, n * sizeof *yi); V(vDSP_DFT_Execute)(z, yr, yi, yr, yi); for (int k = 0; k < n; k++) CHECK_NEAR(yr[k], creal(want[k]), tol);
		V(vDSP_DFT_DestroySetup)(z);
	}
	for (int l = 1; l < 6; l++) { int n = lengths[l] * 2 > N_MAX ? lengths[l] : lengths[l] * 2; static REAL real[N_MAX]; for (int j = 0; j < n; j++) real[j] = (j & 1 ? xi : xr)[j / 2];
		V2(vDSP_DFT_Setup) f = V(vDSP_DFT_zrop_CreateSetup)(NULL, n, 1), i = V(vDSP_DFT_zrop_CreateSetup)(f, n, -1); CHECK(f && i); FN(dft)(real, NULL, 1, n, 1, want); V(vDSP_DFT_Execute)(f, xr, xi, yr, yi);
		CHECK_NEAR(yr[0], 2 * creal(want[0]), tol); CHECK_NEAR(yi[0], 2 * creal(want[n / 2]), tol); for (int k = 1; k < n / 2; k++) { CHECK_NEAR(yr[k], 2 * creal(want[k]), tol); CHECK_NEAR(yi[k], 2 * cimag(want[k]), tol); }
		V(vDSP_DFT_Execute)(i, yr, yi, yr, yi); for (int j = 0; j < n / 2; j++) CHECK_NEAR(yr[j], 2.0 * n * xr[j], tol * n); V(vDSP_DFT_DestroySetup)(f); V(vDSP_DFT_DestroySetup)(i); }
	CHECK(V(vDSP_DFT_zop_CreateSetup)(NULL, 7 * 8, 1) == NULL); CHECK(V(vDSP_DFT_zop_CreateSetup)(NULL, 4, 1) == NULL); CHECK(V(vDSP_DFT_zrop_CreateSetup)(NULL, 8, 1) == NULL);
}
#undef a
#undef b
#undef c
#undef d
#undef o
#undef p
#undef LEN
#undef TOL
#undef EACH
#undef A
#undef B
#undef Cc
#undef Dd
#undef EXPECT
#undef T1
#undef T2
#undef T2R
#undef T3
#undef T4
#undef TS
#undef R
#undef I
#undef X
#undef Y
#undef U
#undef VV
#undef WW
#undef ZE
#undef RV
#undef FIXT
#undef FIXU
#undef N_MAX
