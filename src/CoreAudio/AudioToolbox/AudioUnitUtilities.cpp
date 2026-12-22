/*
This file is part of Darling.

Copyright (C) 2020 Lubos Dolezel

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

#include <AudioToolbox/AudioUnitUtilities.h>
#include <AudioToolbox/AudioUnitProperties.h>
#include <Block.h>
#include <CoreAudio/HostTime.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <vector>
#include <AudioToolbox/AudioWorkInterval.h>
#include <os/workgroup_private.h>

// Changes are posted to all listeners of the process that asked for them, except for the one
// that made them, and delivered on the listener's run loop or queue.

namespace {

struct Subject
{
	void* object;
	AudioUnitEvent event;
};

struct Posted : Subject
{
	UInt64 time;
	AudioUnitParameterValue value;
};

bool isProperty(const AudioUnitEvent& e) { return e.mEventType == kAudioUnitEvent_PropertyChange; }

bool sameArgument(const AudioUnitEvent& a, const AudioUnitEvent& b)
{
	if (a.mEventType != b.mEventType)
		return false;
	if (isProperty(a))
	{
		const AudioUnitProperty &x = a.mArgument.mProperty, &y = b.mArgument.mProperty;
		return x.mAudioUnit == y.mAudioUnit && x.mPropertyID == y.mPropertyID && x.mScope == y.mScope && x.mElement == y.mElement;
	}
	const AudioUnitParameter &x = a.mArgument.mParameter, &y = b.mArgument.mParameter;
	return x.mAudioUnit == y.mAudioUnit && x.mParameterID == y.mParameterID && x.mScope == y.mScope && x.mElement == y.mElement;
}

AudioUnitEvent valueChange(const AudioUnitParameter& parameter)
{
	AudioUnitEvent e = {};
	e.mEventType = kAudioUnitEvent_ParameterValueChange;
	e.mArgument.mParameter = parameter;
	return e;
}

} // namespace

struct AUListenerBase : std::enable_shared_from_this<AUListenerBase>
{
	AUParameterListenerProc parameterProc = nullptr;
	AUEventListenerProc eventProc = nullptr;
	AUParameterListenerBlock parameterBlock = nullptr;
	AUEventListenerBlock eventBlock = nullptr;
	void* user = nullptr;
	CFRunLoopRef runLoop = nullptr;
	CFStringRef mode = nullptr;
	CFRunLoopTimerRef timer = nullptr;
	dispatch_queue_t queue = nullptr;
	Float64 interval = 0, granularity = 0;	// in seconds

	std::vector<Subject> subjects;
	std::vector<Posted> posted;
	bool scheduled = false, disposed = false;
	UInt64 delivered = 0;

	~AUListenerBase()
	{
		if (parameterBlock)
			Block_release(parameterBlock);
		if (eventBlock)
			Block_release(eventBlock);
		if (runLoop)
			CFRelease(runLoop);
		if (mode)
			CFRelease(mode);
		if (timer)
			CFRelease(timer);
		if (queue)
			dispatch_release(queue);
	}
	void post(const Posted& p);
	void schedule();
	void deliver();
};

typedef std::shared_ptr<AUListenerBase> Listener;
static std::recursive_mutex g_mutex;	// guards everything about listeners
static std::vector<Listener> g_listeners;

static Listener find(AUListenerBase* listener)
{
	for (const Listener& l : g_listeners)
		if (l.get() == listener)
			return l;
	return nullptr;
}

// Called with the mutex held
void AUListenerBase::post(const Posted& p)
{
	if (p.event.mEventType == kAudioUnitEvent_ParameterValueChange)
		// of several changes within the granularity only the last one counts
		for (size_t i = posted.size(); i-- > 0;)
		{
			Posted& earlier = posted[i];
			if (earlier.event.mEventType != kAudioUnitEvent_ParameterValueChange)
				break;	// not across the ends of a gesture
			if (earlier.object == p.object && sameArgument(earlier.event, p.event))
			{
				if (AudioConvertHostTimeToNanos(p.time - earlier.time) * 1e-9 > granularity)
					break;
				earlier.time = p.time;
				earlier.value = p.value;
				return;
			}
		}
	posted.push_back(p);
	schedule();
}

void AUListenerBase::schedule()
{
	if (scheduled || disposed)
		return;
	scheduled = true;
	const Float64 since = delivered ? AudioConvertHostTimeToNanos(AudioGetCurrentHostTime() - delivered) * 1e-9 : interval;
	const Float64 wait = std::max(0.0, interval - since);
	if (timer)
	{
		CFRunLoopTimerSetNextFireDate(timer, CFAbsoluteTimeGetCurrent() + wait);
		CFRunLoopWakeUp(runLoop);
		return;
	}
	dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, int64_t(wait * NSEC_PER_SEC)), queue, new Listener(shared_from_this()), [](void* context) {
		Listener* self = static_cast<Listener*>(context);
		(*self)->deliver();
		delete self;
	});
}

void AUListenerBase::deliver()
{
	const Listener keep = shared_from_this();
	std::vector<Posted> events;
	{
		std::lock_guard<std::recursive_mutex> l(g_mutex);
		scheduled = false;
		delivered = AudioGetCurrentHostTime();
		events.swap(posted);
	}
	for (const Posted& p : events)
	{
		{
			// disposed of, or no longer interested, since an earlier event
			std::lock_guard<std::recursive_mutex> l(g_mutex);
			if (disposed)
				return;
			if (std::none_of(subjects.begin(), subjects.end(), [&](const Subject& s) { return s.object == p.object && sameArgument(s.event, p.event); }))
				continue;
		}
		if (parameterProc)
			parameterProc(user, p.object, &p.event.mArgument.mParameter, p.value);
		else if (parameterBlock)
			parameterBlock(p.object, &p.event.mArgument.mParameter, p.value);
		else if (eventProc)
			eventProc(user, p.object, &p.event, p.time, p.value);
		else
			eventBlock(p.object, &p.event, p.time, p.value);
	}
}

static OSStatus create(const Listener& listener, CFRunLoopRef runLoop, CFStringRef mode, dispatch_queue_t queue, AUListenerBase** out)
{
	if (queue)
	{
		dispatch_retain(queue);
		listener->queue = queue;
	}
	else
	{
		listener->runLoop = (CFRunLoopRef) CFRetain(runLoop ? runLoop : CFRunLoopGetCurrent());
		listener->mode = (CFStringRef) CFRetain(mode ? mode : kCFRunLoopDefaultMode);
		// sleeps until something is posted
		CFRunLoopTimerContext context = { 0, listener.get(), nullptr, nullptr, nullptr };
		listener->timer = CFRunLoopTimerCreate(nullptr, CFAbsoluteTimeGetCurrent() + 1e10, 1e10, 0, 0, [](CFRunLoopTimerRef, void* info) {
			Listener self;
			{
				std::lock_guard<std::recursive_mutex> l(g_mutex);
				self = find(static_cast<AUListenerBase*>(info));
			}
			if (self)
				self->deliver();
		}, &context);
		CFRunLoopAddTimer(listener->runLoop, listener->timer, listener->mode);
	}
	std::lock_guard<std::recursive_mutex> l(g_mutex);
	g_listeners.push_back(listener);
	*out = listener.get();
	return noErr;
}

OSStatus AUListenerCreate(AUParameterListenerProc proc, void* user, CFRunLoopRef runLoop, CFStringRef mode, Float32 interval, AUParameterListenerRef* out)
{
	if (!proc || !out)
		return kAudio_ParamError;
	Listener l = std::make_shared<AUListenerBase>();
	l->parameterProc = proc;
	l->user = user;
	l->interval = l->granularity = std::max(interval, 0.0f);
	return create(l, runLoop, mode, nullptr, out);
}

OSStatus AUListenerCreateWithDispatchQueue(AUParameterListenerRef* out, Float32 interval, dispatch_queue_t queue, AUParameterListenerBlock block)
{
	if (!out || !queue || !block)
		return kAudio_ParamError;
	Listener l = std::make_shared<AUListenerBase>();
	l->parameterBlock = Block_copy(block);
	l->interval = l->granularity = std::max(interval, 0.0f);
	return create(l, nullptr, nullptr, queue, out);
}

OSStatus AUEventListenerCreate(AUEventListenerProc proc, void* user, CFRunLoopRef runLoop, CFStringRef mode, Float32 interval, Float32 granularity, AUEventListenerRef* out)
{
	if (!proc || !out)
		return kAudio_ParamError;
	Listener l = std::make_shared<AUListenerBase>();
	l->eventProc = proc;
	l->user = user;
	l->interval = std::max(interval, 0.0f);
	l->granularity = std::max(granularity, 0.0f);
	return create(l, runLoop, mode, nullptr, out);
}

OSStatus AUEventListenerCreateWithDispatchQueue(AUEventListenerRef* out, Float32 interval, Float32 granularity, dispatch_queue_t queue, AUEventListenerBlock block)
{
	if (!out || !queue || !block)
		return kAudio_ParamError;
	Listener l = std::make_shared<AUListenerBase>();
	l->eventBlock = Block_copy(block);
	l->interval = std::max(interval, 0.0f);
	l->granularity = std::max(granularity, 0.0f);
	return create(l, nullptr, nullptr, queue, out);
}

// A unit tells about its properties itself
static void propertyChanged(void* listener, AudioUnit unit, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element)
{
	std::lock_guard<std::recursive_mutex> l(g_mutex);
	const Listener self = find(static_cast<AUListenerBase*>(listener));
	if (!self)
		return;
	AudioUnitEvent e = {};
	e.mEventType = kAudioUnitEvent_PropertyChange;
	e.mArgument.mProperty = { unit, id, scope, element };
	for (const Subject& s : self->subjects)
		if (sameArgument(s.event, e))
		{
			Posted p;
			p.object = s.object;
			p.event = e;
			p.time = AudioGetCurrentHostTime();
			p.value = 0;
			self->post(p);
		}
}

// Whether a listener wants to hear about a property at all, as the units know only that
static size_t countProperty(const Listener& l, const AudioUnitProperty& property)
{
	return std::count_if(l->subjects.begin(), l->subjects.end(), [&](const Subject& s) {
		return isProperty(s.event) && s.event.mArgument.mProperty.mAudioUnit == property.mAudioUnit && s.event.mArgument.mProperty.mPropertyID == property.mPropertyID;
	});
}

static void stopListening(const Listener& l, const AudioUnitProperty& property)
{
	if (!countProperty(l, property))
		AudioUnitRemovePropertyListenerWithUserData(property.mAudioUnit, property.mPropertyID, propertyChanged, l.get());
}

OSStatus AUListenerDispose(AUParameterListenerRef listener)
{
	std::lock_guard<std::recursive_mutex> l(g_mutex);
	const Listener self = find(listener);
	if (!self)
		return kAudio_ParamError;
	self->disposed = true;
	std::vector<Subject> subjects;
	subjects.swap(self->subjects);
	for (const Subject& s : subjects)
		if (isProperty(s.event))
			stopListening(self, s.event.mArgument.mProperty);
	if (self->timer)
		CFRunLoopTimerInvalidate(self->timer);
	g_listeners.erase(std::find(g_listeners.begin(), g_listeners.end(), self));
	return noErr;
}

OSStatus AUEventListenerAddEventType(AUEventListenerRef listener, void* object, const AudioUnitEvent* event)
{
	if (!event)
		return kAudio_ParamError;
	std::lock_guard<std::recursive_mutex> l(g_mutex);
	const Listener self = find(listener);
	if (!self)
		return kAudio_ParamError;
	for (const Subject& s : self->subjects)
		if (s.object == object && sameArgument(s.event, *event))
			return noErr;
	if (isProperty(*event) && !countProperty(self, event->mArgument.mProperty))
	{
		OSStatus status = AudioUnitAddPropertyListener(event->mArgument.mProperty.mAudioUnit, event->mArgument.mProperty.mPropertyID, propertyChanged, listener);
		if (status != noErr)
			return status;
	}
	self->subjects.push_back({ object, *event });
	return noErr;
}

OSStatus AUEventListenerRemoveEventType(AUEventListenerRef listener, void* object, const AudioUnitEvent* event)
{
	if (!event)
		return kAudio_ParamError;
	std::lock_guard<std::recursive_mutex> l(g_mutex);
	const Listener self = find(listener);
	if (!self)
		return kAudio_ParamError;
	auto it = std::find_if(self->subjects.begin(), self->subjects.end(), [&](const Subject& s) { return s.object == object && sameArgument(s.event, *event); });
	if (it == self->subjects.end())
		return kAudio_ParamError;
	self->subjects.erase(it);
	if (isProperty(*event))
		stopListening(self, event->mArgument.mProperty);
	return noErr;
}

OSStatus AUListenerAddParameter(AUParameterListenerRef listener, void* object, const AudioUnitParameter* parameter)
{
	if (!parameter)
		return kAudio_ParamError;
	const AudioUnitEvent e = valueChange(*parameter);
	return AUEventListenerAddEventType(listener, object, &e);
}

OSStatus AUListenerRemoveParameter(AUParameterListenerRef listener, void* object, const AudioUnitParameter* parameter)
{
	if (!parameter)
		return kAudio_ParamError;
	const AudioUnitEvent e = valueChange(*parameter);
	return AUEventListenerRemoveEventType(listener, object, &e);
}

// The sender is not told; with an object, other objects of the same listener are
OSStatus AUEventListenerNotify(AUEventListenerRef sender, void* sendingObject, const AudioUnitEvent* event)
{
	if (!event)
		return kAudio_ParamError;
	const bool isValue = event->mEventType == kAudioUnitEvent_ParameterValueChange;
	const bool any = isValue && event->mArgument.mParameter.mParameterID == kAUParameterListener_AnyParameter;
	const UInt64 now = AudioGetCurrentHostTime();
	std::lock_guard<std::recursive_mutex> l(g_mutex);
	for (const Listener& listener : g_listeners)
		for (const Subject& s : listener->subjects)
		{
			if (listener.get() == sender && s.object == sendingObject)
				continue;
			// "any" stands for all parameters of the unit
			if (any ? s.event.mEventType != kAudioUnitEvent_ParameterValueChange || s.event.mArgument.mParameter.mAudioUnit != event->mArgument.mParameter.mAudioUnit : !sameArgument(s.event, *event))
				continue;
			Posted p;
			p.object = s.object;
			p.event = s.event;
			p.time = now;
			p.value = 0;
			if (isValue)
			{
				const AudioUnitParameter& parameter = s.event.mArgument.mParameter;
				AudioUnitGetParameter(parameter.mAudioUnit, parameter.mParameterID, parameter.mScope, parameter.mElement, &p.value);
			}
			listener->post(p);
		}
	return noErr;
}

OSStatus AUParameterListenerNotify(AUParameterListenerRef sender, void* sendingObject, const AudioUnitParameter* parameter)
{
	if (!parameter)
		return kAudio_ParamError;
	const AudioUnitEvent e = valueChange(*parameter);
	return AUEventListenerNotify(sender, sendingObject, &e);
}

OSStatus AUParameterSet(AUParameterListenerRef sender, void* sendingObject, const AudioUnitParameter* parameter, AudioUnitParameterValue value, UInt32 offset)
{
	if (!parameter)
		return kAudio_ParamError;
	OSStatus status = AudioUnitSetParameter(parameter->mAudioUnit, parameter->mParameterID, parameter->mScope, parameter->mElement, value, offset);
	return status == noErr ? AUParameterListenerNotify(sender, sendingObject, parameter) : status;
}

// MARK: Displaying values

static bool getInfo(const AudioUnitParameter* parameter, AudioUnitParameterInfo& info)
{
	UInt32 size = sizeof(info);
	info = {};
	if (!parameter || AudioUnitGetProperty(parameter->mAudioUnit, kAudioUnitProperty_ParameterInfo, parameter->mScope, parameter->mParameterID, &info, &size) != noErr)
		return false;
	if ((info.flags & kAudioUnitParameterFlag_CFNameRelease) && info.cfNameString)
		CFRelease(info.cfNameString);
	return true;
}

// The position is what the display flag makes of the value, both from 0 to 1
AudioUnitParameterValue AUParameterValueFromLinear(Float32 linear, const AudioUnitParameter* parameter)
{
	AudioUnitParameterInfo info;
	if (!getInfo(parameter, info))
		return linear;
	Float64 x = std::max(0.0f, std::min(1.0f, linear));
	const Float64 min = info.minValue, max = info.maxValue;
	switch (info.flags & kAudioUnitParameterFlag_DisplayMask)
	{
		case kAudioUnitParameterFlag_DisplaySquareRoot: x = x * x; break;
		case kAudioUnitParameterFlag_DisplaySquared: x = std::sqrt(x); break;
		case kAudioUnitParameterFlag_DisplayCubed: x = std::cbrt(x); break;
		case kAudioUnitParameterFlag_DisplayCubeRoot: x = x * x * x; break;
		case kAudioUnitParameterFlag_DisplayExponential: x = std::log1p(x * (M_E - 1)); break;
		case kAudioUnitParameterFlag_DisplayLogarithmic:
			if (min > 0 && max > min)
				return min * std::pow(max / min, x);
			break;
	}
	return min + x * (max - min);
}

Float32 AUParameterValueToLinear(AudioUnitParameterValue value, const AudioUnitParameter* parameter)
{
	AudioUnitParameterInfo info;
	if (!getInfo(parameter, info) || info.maxValue <= info.minValue)
		return value;
	const Float64 min = info.minValue, max = info.maxValue, v = std::max(min, std::min<Float64>(max, value)), x = (v - min) / (max - min);
	switch (info.flags & kAudioUnitParameterFlag_DisplayMask)
	{
		case kAudioUnitParameterFlag_DisplaySquareRoot: return std::sqrt(x);
		case kAudioUnitParameterFlag_DisplaySquared: return x * x;
		case kAudioUnitParameterFlag_DisplayCubed: return x * x * x;
		case kAudioUnitParameterFlag_DisplayCubeRoot: return std::cbrt(x);
		case kAudioUnitParameterFlag_DisplayExponential: return std::expm1(x) / (M_E - 1);
		case kAudioUnitParameterFlag_DisplayLogarithmic:
			if (min > 0)
				return std::log(v / min) / std::log(max / min);
			break;
	}
	return x;
}

// `digits` significant ones; for frequencies digits after the point
char* AUParameterFormatValue(Float64 value, const AudioUnitParameter* parameter, char* buffer, UInt32 digits)
{
	AudioUnitParameterInfo info;
	int places = digits;
	if (!(getInfo(parameter, info) && info.unit == kAudioUnitParameterUnit_Hertz) && value != 0 && std::isfinite(value))
		places = std::max(0, int(digits) - 1 - int(std::floor(std::log10(std::fabs(value)))));
	snprintf(buffer, 32, "%.*f", std::min(places, 15), value);
	return buffer;
}

os_workgroup_interval_t AudioWorkIntervalCreate(const char* name, os_clockid_t clock, os_workgroup_attr_t attr)
{
	os_workgroup_attr_s own = OS_WORKGROUP_ATTR_INITIALIZER_DEFAULT;
	if (attr)
		own = *attr;
	if (os_workgroup_attr_set_interval_type(&own, OS_WORKGROUP_INTERVAL_TYPE_AUDIO_CLIENT) != 0)
		return nullptr;
	return os_workgroup_interval_create(name, clock, &own);
}
