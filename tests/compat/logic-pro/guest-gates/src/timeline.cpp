/* LINK: cxx */
/* The device clock model against a synthetic device: exact progression, jitter
 * rejection, drift tracking and visible discontinuities. */
#include "check.h"
#include "../../../../../src/CoreAudio/CoreAudio/Timeline.h"

static const double kHz = 1e9;

static void exact_device(void)
{
	Timeline t(48000, kHz);
	CHECK(!t.valid(), "no anchor before the first observation");
	const double start = 5e15;
	for (int i = 0; i < 1000; i++) {
		t.observe(i * 256.0, start + i * 256.0 * kHz / 48000);
		CHECK_NEAR(t.hostForSample(i * 256.0) - start, i * 256.0 * kHz / 48000, 100);
	}
	CHECK_NEAR(t.rateScalar(), 1, 1e-7); /* host ticks this large resolve to one tick */
	CHECK_NEAR(t.sampleForHost(t.hostForSample(12345.5)), 12345.5, 1e-3);
	CHECK_EQ(t.discontinuities(), 0);
}

static void jitter_is_filtered(void)
{
	Timeline t(48000, kHz);
	double previous = 0, worst = 0;
	for (int i = 0; i < 20000; i++) {
		const double ideal = i * 128.0 * kHz / 48000, jitter = ((i * 7919) % 2001 - 1000) * 1000.0; /* +-1 ms */
		t.observe(i * 128.0, ideal + jitter);
		const double host = t.hostForSample(i * 128.0);
		CHECK(i == 0 || host > previous, "host time must advance");
		previous = host;
		if (i > 10000) worst = fmax(worst, fabs(host - ideal));
	}
	CHECK(worst < 1e5, "1 ms of jitter must come out below 0.1 ms");
	CHECK_EQ(t.discontinuities(), 0);
}

static void drift_is_tracked(void)
{
	const double actual = 48000 * (1 + 150e-6); /* a device running 150 ppm fast */
	Timeline t(48000, kHz);
	for (int i = 0; i < 20000; i++) t.observe(i * 512.0, i * 512.0 * kHz / actual);
	CHECK_NEAR(t.rateScalar(), 48000 / actual, 1e-6);
	CHECK_NEAR(t.hostForSample(1e7) - 1e7 * kHz / actual, 0, 2e4);
}

static void breaks_are_counted(void)
{
	Timeline t(44100, kHz);
	for (int i = 0; i < 100; i++) t.observe(i * 512.0, i * 512.0 * kHz / 44100);
	const double before = t.hostForSample(99 * 512.0);
	t.observe(100 * 512.0, 100 * 512.0 * kHz / 44100 + 1e9); /* suspended for a second */
	CHECK_EQ(t.discontinuities(), 1);
	CHECK_NEAR(t.hostForSample(100 * 512.0), 100 * 512.0 * kHz / 44100 + 1e9, 1);
	t.observe(101 * 512.0, before - 1e9); /* host clock measurement jumping backwards */
	CHECK_EQ(t.discontinuities(), 2);
	CHECK(t.hostForSample(101 * 512.0) > before, "never backwards");
}

int main(void) { CASE(exact_device); CASE(jitter_is_filtered); CASE(drift_is_tracked); CASE(breaks_are_counted); return CHECK_DONE(); }
