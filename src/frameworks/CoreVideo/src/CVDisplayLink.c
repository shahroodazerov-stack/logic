/*
 This file is part of Darling.

 Copyright (C) 2026 Darling Developers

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

#include <Block.h>
#include <CoreFoundation/CFRuntime.h>
#include <CoreVideo/CVDisplayLink.h>
#include <CoreVideo/CVHostTime.h>
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <pthread.h>

const CVTime kCVZeroTime = {0, 1, 0};
const CVTime kCVIndefiniteTime = {0, 0, kCVTimeIsIndefinite};

// Video time is counted in these units per second, which divides evenly by
// the usual refresh rates.
#define VIDEO_TIME_SCALE 24000000

uint64_t CVGetCurrentHostTime(void)
{
	return mach_absolute_time();
}

double CVGetHostClockFrequency(void)
{
	mach_timebase_info_data_t base;
	mach_timebase_info(&base);
	return 1e9 * base.denom / base.numer;
}

uint32_t CVGetHostClockMinimumTimeDelta(void)
{
	return 1;
}

// Shared by a link and the threads it starts, so that a link can be released
// while its last callback is still running.
typedef struct {
	int references;
	pthread_mutex_t lock;
	pthread_cond_t changed;
	unsigned generation; // of the thread that may call back; 0 when stopped
	unsigned generations;
	CVDisplayLinkOutputCallback callback;
	void* context;
	CVDisplayLinkOutputHandler handler;
	CGDirectDisplayID display;
	double rate;
	uint64_t start, last; // host times
	double actualPeriod;
} State;

struct __CVDisplayLink {
	CFRuntimeBase base;
	State* state;
};

static void releaseState(State* state)
{
	pthread_mutex_lock(&state->lock);
	int left = --state->references;
	pthread_mutex_unlock(&state->lock);
	if (left != 0)
		return;
	if (state->handler != NULL)
		Block_release(state->handler);
	pthread_cond_destroy(&state->changed);
	pthread_mutex_destroy(&state->lock);
	free(state);
}

static void finalize(CFTypeRef object)
{
	State* state = ((CVDisplayLinkRef) object)->state;
	pthread_mutex_lock(&state->lock);
	state->generation = 0;
	pthread_cond_broadcast(&state->changed);
	pthread_mutex_unlock(&state->lock);
	releaseState(state);
}

CFTypeID CVDisplayLinkGetTypeID(void)
{
	static const CFRuntimeClass class = {
		.className = "CVDisplayLink",
		.finalize = finalize,
	};
	static CFTypeID type;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		type = _CFRuntimeRegisterClass(&class);
	});
	return type;
}

static double refreshRate(CGDirectDisplayID display)
{
	double rate = 0;
	CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display);
	if (mode != NULL)
	{
		rate = CGDisplayModeGetRefreshRate(mode);
		CGDisplayModeRelease(mode);
	}
	// Documented: 0 for displays without a fixed rate.
	return rate >= 1 ? rate : 60;
}

static bool isActive(CGDirectDisplayID display)
{
	CGDirectDisplayID displays[32];
	uint32_t count = 0;
	if (CGGetActiveDisplayList(32, displays, &count) != kCGErrorSuccess)
		return false;
	for (uint32_t i = 0; i < count; i++)
		if (displays[i] == display)
			return true;
	return false;
}

CVReturn CVDisplayLinkCreateWithCGDisplays(CGDirectDisplayID* displays, CFIndex count, CVDisplayLinkRef* out)
{
	if (displays == NULL || count <= 0 || out == NULL)
		return kCVReturnInvalidArgument;
	*out = NULL;
	for (CFIndex i = 0; i < count; i++)
		if (!isActive(displays[i]))
			return kCVReturnInvalidDisplay;
	CVDisplayLinkRef self = (CVDisplayLinkRef) _CFRuntimeCreateInstance(NULL, CVDisplayLinkGetTypeID(),
			sizeof(struct __CVDisplayLink) - sizeof(CFRuntimeBase), NULL);
	State* state = calloc(1, sizeof(State));
	if (self == NULL || state == NULL)
	{
		free(state);
		return kCVReturnAllocationFailed;
	}
	state->references = 1;
	pthread_mutex_init(&state->lock, NULL);
	pthread_cond_init(&state->changed, NULL);
	state->display = displays[0];
	state->rate = refreshRate(displays[0]);
	self->state = state;
	*out = self;
	return kCVReturnSuccess;
}

CVReturn CVDisplayLinkCreateWithCGDisplay(CGDirectDisplayID display, CVDisplayLinkRef* out)
{
	return CVDisplayLinkCreateWithCGDisplays(&display, 1, out);
}

CVReturn CVDisplayLinkCreateWithActiveCGDisplays(CVDisplayLinkRef* out)
{
	CGDirectDisplayID displays[32];
	uint32_t count = 0;
	if (CGGetActiveDisplayList(32, displays, &count) != kCGErrorSuccess || count == 0)
		return kCVReturnInvalidDisplay;
	return CVDisplayLinkCreateWithCGDisplays(displays, count, out);
}

CVReturn CVDisplayLinkCreateWithOpenGLDisplayMask(CGOpenGLDisplayMask mask, CVDisplayLinkRef* out)
{
	CGDirectDisplayID displays[32], chosen[32];
	uint32_t count = 0;
	CFIndex choices = 0;
	if (CGGetActiveDisplayList(32, displays, &count) != kCGErrorSuccess)
		return kCVReturnInvalidDisplay;
	for (uint32_t i = 0; i < count; i++)
		if (mask & CGDisplayIDToOpenGLDisplayMask(displays[i]))
			chosen[choices++] = displays[i];
	if (choices == 0)
		return kCVReturnInvalidDisplay;
	return CVDisplayLinkCreateWithCGDisplays(chosen, choices, out);
}

CVReturn CVDisplayLinkSetCurrentCGDisplay(CVDisplayLinkRef link, CGDirectDisplayID display)
{
	if (link == NULL)
		return kCVReturnInvalidArgument;
	if (!isActive(display))
		return kCVReturnInvalidDisplay;
	double rate = refreshRate(display);
	pthread_mutex_lock(&link->state->lock);
	link->state->display = display;
	link->state->rate = rate;
	pthread_mutex_unlock(&link->state->lock);
	return kCVReturnSuccess;
}

CVReturn CVDisplayLinkSetCurrentCGDisplayFromOpenGLContext(CVDisplayLinkRef link, CGLContextObj context, CGLPixelFormatObj format)
{
	if (link == NULL || context == NULL || format == NULL)
		return kCVReturnInvalidArgument;
	// The renderer of the context drives the displays of its virtual screen.
	GLint screen = 0, mask = 0;
	if (CGLGetVirtualScreen(context, &screen) != kCGLNoError)
		return kCVReturnInvalidArgument;
	CGDirectDisplayID displays[32];
	uint32_t count = 0;
	if (CGLDescribePixelFormat(format, screen, kCGLPFADisplayMask, &mask) == kCGLNoError &&
		CGGetActiveDisplayList(32, displays, &count) == kCGErrorSuccess)
		for (uint32_t i = 0; i < count; i++)
			if ((CGOpenGLDisplayMask) mask & CGDisplayIDToOpenGLDisplayMask(displays[i]))
				return CVDisplayLinkSetCurrentCGDisplay(link, displays[i]);
	return CVDisplayLinkSetCurrentCGDisplay(link, CGMainDisplayID());
}

CGDirectDisplayID CVDisplayLinkGetCurrentCGDisplay(CVDisplayLinkRef link)
{
	if (link == NULL)
		return kCGNullDirectDisplay;
	pthread_mutex_lock(&link->state->lock);
	CGDirectDisplayID display = link->state->display;
	pthread_mutex_unlock(&link->state->lock);
	return display;
}

static void setTarget(State* state, CVDisplayLinkOutputCallback callback, void* context, CVDisplayLinkOutputHandler handler)
{
	pthread_mutex_lock(&state->lock);
	CVDisplayLinkOutputHandler old = state->handler;
	state->callback = callback;
	state->context = context;
	state->handler = handler;
	pthread_mutex_unlock(&state->lock);
	if (old != NULL)
		Block_release(old);
}

CVReturn CVDisplayLinkSetOutputCallback(CVDisplayLinkRef link, CVDisplayLinkOutputCallback callback, void* context)
{
	if (link == NULL)
		return kCVReturnInvalidArgument;
	setTarget(link->state, callback, context, NULL);
	return kCVReturnSuccess;
}

CVReturn CVDisplayLinkSetOutputHandler(CVDisplayLinkRef link, CVDisplayLinkOutputHandler handler)
{
	if (link == NULL || handler == NULL)
		return kCVReturnInvalidArgument;
	setTarget(link->state, NULL, NULL, Block_copy(handler));
	return kCVReturnSuccess;
}

static void fillTime(State* state, uint64_t host, CVTimeStamp* stamp)
{
	*stamp = (CVTimeStamp) {
		.videoTimeScale = VIDEO_TIME_SCALE,
		.videoTime = (int64_t) (host - state->start) / CVGetHostClockFrequency() * VIDEO_TIME_SCALE,
		.hostTime = host,
		.rateScalar = 1,
		.videoRefreshPeriod = VIDEO_TIME_SCALE / state->rate,
		.flags = kCVTimeStampVideoHostTimeValid | kCVTimeStampVideoRefreshPeriodValid | kCVTimeStampRateScalarValid,
	};
}

typedef struct {
	CVDisplayLinkRef link; // only an address: not retained
	State* state;
	unsigned generation;
} Start;

static void* run(void* argument)
{
	Start start = *(Start*) argument;
	free(argument);
	State* state = start.state;
	pthread_setname_np("CVDisplayLink");
	double frequency = CVGetHostClockFrequency();

	pthread_mutex_lock(&state->lock);
	uint64_t due = state->start;
	while (state->generation == start.generation)
	{
		uint64_t period = frequency / state->rate;
		uint64_t now = CVGetCurrentHostTime();
		due += period;
		// After a late callback go on with the next refresh; the missed ones
		// are gone.
		if (due < now)
			due += (now - due + period - 1) / period * period;
		while (state->generation == start.generation && now < due)
		{
			struct timespec left;
			uint64_t nanoseconds = (due - now) / frequency * 1e9 + 1;
			left.tv_sec = nanoseconds / 1000000000;
			left.tv_nsec = nanoseconds % 1000000000;
			pthread_cond_timedwait_relative_np(&state->changed, &state->lock, &left);
			now = CVGetCurrentHostTime();
		}
		if (state->generation != start.generation)
			break;

		if (state->last != 0)
			state->actualPeriod = (now - state->last) / frequency;
		state->last = now;
		CVTimeStamp nowStamp, outputStamp;
		fillTime(state, now, &nowStamp);
		fillTime(state, due + period, &outputStamp);
		CVDisplayLinkOutputCallback callback = state->callback;
		void* context = state->context;
		CVDisplayLinkOutputHandler handler = state->handler != NULL ? Block_copy(state->handler) : NULL;
		pthread_mutex_unlock(&state->lock);

		CVOptionFlags flags = 0;
		if (callback != NULL)
			callback(start.link, &nowStamp, &outputStamp, 0, &flags, context);
		else if (handler != NULL)
			handler(start.link, &nowStamp, &outputStamp, 0, &flags);
		if (handler != NULL)
			Block_release(handler);
		pthread_mutex_lock(&state->lock);
	}
	pthread_mutex_unlock(&state->lock);
	releaseState(state);
	return NULL;
}

CVReturn CVDisplayLinkStart(CVDisplayLinkRef link)
{
	if (link == NULL)
		return kCVReturnInvalidArgument;
	State* state = link->state;
	CVReturn result = kCVReturnSuccess;
	pthread_mutex_lock(&state->lock);
	if (state->generation != 0)
		result = kCVReturnDisplayLinkAlreadyRunning;
	else if (state->callback == NULL && state->handler == NULL)
		result = kCVReturnDisplayLinkCallbacksNotSet;
	else
	{
		Start* start = malloc(sizeof(*start));
		if (++state->generations == 0)
			++state->generations;
		*start = (Start) {link, state, state->generations};
		state->start = CVGetCurrentHostTime();
		state->last = 0;

		pthread_attr_t attributes;
		pthread_t thread;
		pthread_attr_init(&attributes);
		pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
		if (pthread_create(&thread, &attributes, run, start) == 0)
		{
			state->generation = state->generations;
			state->references++;
		}
		else
		{
			free(start);
			result = kCVReturnError;
		}
		pthread_attr_destroy(&attributes);
	}
	pthread_mutex_unlock(&state->lock);
	return result;
}

CVReturn CVDisplayLinkStop(CVDisplayLinkRef link)
{
	if (link == NULL)
		return kCVReturnInvalidArgument;
	State* state = link->state;
	pthread_mutex_lock(&state->lock);
	bool running = state->generation != 0;
	state->generation = 0;
	pthread_cond_broadcast(&state->changed);
	pthread_mutex_unlock(&state->lock);
	return running ? kCVReturnSuccess : kCVReturnDisplayLinkNotRunning;
}

Boolean CVDisplayLinkIsRunning(CVDisplayLinkRef link)
{
	if (link == NULL)
		return false;
	pthread_mutex_lock(&link->state->lock);
	bool running = link->state->generation != 0;
	pthread_mutex_unlock(&link->state->lock);
	return running;
}

CVTime CVDisplayLinkGetNominalOutputVideoRefreshPeriod(CVDisplayLinkRef link)
{
	if (link == NULL)
		return kCVIndefiniteTime;
	pthread_mutex_lock(&link->state->lock);
	CVTime time = {VIDEO_TIME_SCALE / link->state->rate, VIDEO_TIME_SCALE, 0};
	pthread_mutex_unlock(&link->state->lock);
	return time;
}

CVTime CVDisplayLinkGetOutputVideoLatency(CVDisplayLinkRef link)
{
	// The window system does not tell.
	return kCVIndefiniteTime;
}

double CVDisplayLinkGetActualOutputVideoRefreshPeriod(CVDisplayLinkRef link)
{
	if (link == NULL)
		return 0;
	pthread_mutex_lock(&link->state->lock);
	// Documented: 0 when it is not running.
	double period = link->state->generation != 0 ? link->state->actualPeriod : 0;
	pthread_mutex_unlock(&link->state->lock);
	return period;
}

CVReturn CVDisplayLinkGetCurrentTime(CVDisplayLinkRef link, CVTimeStamp* time)
{
	if (link == NULL || time == NULL)
		return kCVReturnInvalidArgument;
	pthread_mutex_lock(&link->state->lock);
	bool running = link->state->generation != 0;
	if (running)
		fillTime(link->state, CVGetCurrentHostTime(), time);
	pthread_mutex_unlock(&link->state->lock);
	return running ? kCVReturnSuccess : kCVReturnDisplayLinkNotRunning;
}

CVReturn CVDisplayLinkTranslateTime(CVDisplayLinkRef link, const CVTimeStamp* in, CVTimeStamp* out)
{
	if (link == NULL || in == NULL || out == NULL)
		return kCVReturnInvalidArgument;
	uint64_t host = in->hostTime;
	pthread_mutex_lock(&link->state->lock);
	State* state = link->state;
	bool known = in->flags & kCVTimeStampHostTimeValid;
	if (!known && in->flags & kCVTimeStampVideoTimeValid && in->videoTimeScale > 0)
	{
		known = true;
		host = state->start + (int64_t) (in->videoTime / (double) in->videoTimeScale * CVGetHostClockFrequency());
	}
	// What is wanted is said by the flags of the output.
	uint64_t wanted = out->flags;
	bool running = state->generation != 0;
	if (known && running)
	{
		fillTime(state, host, out);
		if (wanted != 0)
			out->flags &= wanted;
	}
	pthread_mutex_unlock(&state->lock);
	return !known ? kCVReturnInvalidArgument : running ? kCVReturnSuccess : kCVReturnDisplayLinkNotRunning;
}

CVDisplayLinkRef CVDisplayLinkRetain(CVDisplayLinkRef link)
{
	if (link != NULL)
		CFRetain(link);
	return link;
}

void CVDisplayLinkRelease(CVDisplayLinkRef link)
{
	if (link != NULL)
		CFRelease(link);
}
