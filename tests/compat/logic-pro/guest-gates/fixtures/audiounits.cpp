/* Stand-ins for third-party version 2 Audio Units: some correct ones, and one for each
 * way a plug-in can go wrong. Tests assemble them into .component bundles. */
#include "AUEffectBase.h"
#include "MusicDeviceBase.h"
#include "fixtures.h"
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <limits>
#include <string>
#include <unistd.h>

#define EXPORT extern "C" __attribute__((visibility("default")))

static int liveInstances;
EXPORT int FixtureLiveInstances(void) { return __sync_add_and_fetch(&liveInstances, 0); }

struct Counted
{
	Counted() { __sync_add_and_fetch(&liveInstances, 1); }
	~Counted() { __sync_sub_and_fetch(&liveInstances, 1); }
};

/* Effect: output = input * gain, delayed by a latency it reports */
class Gain : public AUEffectBase, Counted
{
	struct Kernel : AUKernelBase
	{
		std::vector<Float32> line;
		size_t position = 0;

		Kernel(AUEffectBase* unit) : AUKernelBase(unit) { Reset(); }
		void Reset() override { line.assign(size_t(GetParameter(kFixtureGain_Latency)), 0); position = 0; }

		void Process(const Float32* in, Float32* out, UInt32 frames, UInt32 stride, bool& silence) override
		{
			AudioUnitParameterValue gain, end, step;
			static_cast<Gain*>(mAudioUnit)->Globals()->GetRampSliceStartEnd(kFixtureGain_Gain, gain, end, step);
			for (UInt32 i = 0; i < frames; i++, gain += step)
			{
				Float32 sample = in[i * stride] * gain;
				if (!line.empty())
				{
					std::swap(sample, line[position]);
					position = (position + 1) % line.size();
				}
				out[i * stride] = sample;
			}
		}
	};

public:
	Gain(AudioUnit unit) : AUEffectBase(unit)
	{
		CreateElements();
		Globals()->SetParameter(kFixtureGain_Gain, 1);
		Globals()->SetParameter(kFixtureGain_Latency, 0);
	}
	~Gain() { Cleanup(); }

	AUKernelBase* NewKernel() override { return new Kernel(this); }
	OSStatus Version() override { return 0x10000; }
	Float64 GetLatency() override { return GetParameter(kFixtureGain_Latency) / GetSampleRate(); }

	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		OSStatus status = AUEffectBase::SetParameter(id, scope, element, value, offset);
		if (status == noErr && id == kFixtureGain_Latency)
		{
			Reset(kAudioUnitScope_Global, 0);
			PropertyChanged(kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0);
		}
		return status;
	}

	OSStatus GetParameterInfo(AudioUnitScope scope, AudioUnitParameterID id, AudioUnitParameterInfo& info) override
	{
		if (scope != kAudioUnitScope_Global)
			return kAudioUnitErr_InvalidScope;
		info.flags = kAudioUnitParameterFlag_IsReadable | kAudioUnitParameterFlag_IsWritable;
		switch (id)
		{
			case kFixtureGain_Gain:
				FillInParameterName(info, CFSTR("Gain"), false);
				info.flags |= kAudioUnitParameterFlag_CanRamp;
				info.unit = kAudioUnitParameterUnit_LinearGain;
				info.minValue = 0; info.maxValue = 4; info.defaultValue = 1;
				return noErr;
			case kFixtureGain_Latency:
				FillInParameterName(info, CFSTR("Latency"), false);
				info.unit = kAudioUnitParameterUnit_SampleFrames;
				info.minValue = 0; info.maxValue = 4096; info.defaultValue = 0;
				return noErr;
		}
		return kAudioUnitErr_InvalidParameter;
	}

	OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32& size, Boolean& writable) override
	{
		if (id == kAudioUnitProperty_CocoaUI && scope == kAudioUnitScope_Global)
		{
			size = sizeof(AudioUnitCocoaViewInfo);
			writable = false;
			return noErr;
		}
		return AUEffectBase::GetPropertyInfo(id, scope, element, size, writable);
	}

	OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void* data) override
	{
		if (id == kAudioUnitProperty_CocoaUI && scope == kAudioUnitScope_Global)
		{
			/* <bundle>/Contents/MacOS/<executable> -> <bundle>/Contents/Resources/FixtureView.bundle */
			Dl_info info;
			dladdr((void*) FixtureLiveInstances, &info);
			std::string path = info.dli_fname;
			for (int i = 0; i < 2; i++)
				path.resize(path.rfind('/'));
			path += "/Resources/FixtureView.bundle";
			AudioUnitCocoaViewInfo* view = static_cast<AudioUnitCocoaViewInfo*>(data);
			view->mCocoaAUViewBundleLocation = CFURLCreateFromFileSystemRepresentation(nullptr, (const UInt8*) path.c_str(), path.size(), true);
			view->mCocoaAUViewClass[0] = CFSTR("FixtureViewFactory");
			CFRetain(view->mCocoaAUViewClass[0]);
			return noErr;
		}
		return AUEffectBase::GetProperty(id, scope, element, data);
	}
};
AUDIOCOMPONENT_ENTRY(AUBaseProcessFactory, Gain)

/* Instrument: every note-on is one sample of its velocity, at its offset, on the bus of its
 * group; a held note adds a constant so that a stuck one is visible. Keeps an event log. */
class Pulse : public MusicDeviceBase, Counted
{
	FixtureEventLog m_log = {};
	FixtureEvent m_pending[256];
	UInt32 m_pendingCount = 0, m_nextNote = 1;
	UInt32 m_held = 0;

	void log(UInt32 kind, UInt32 a, UInt32 b, UInt32 offset, UInt32 note)
	{
		if (m_log.count < kFixtureEventLogSize)
			m_log.events[m_log.count++] = { kind, a, b, offset, note };
	}
	OSStatus queue(UInt32 kind, UInt32 a, UInt32 b, UInt32 offset, UInt32 note)
	{
		log(kind, a, b, offset, note);
		if (m_pendingCount == 256)
			return kAudio_MemFullError;
		m_pending[m_pendingCount++] = { kind, a, b, offset, note };
		return noErr;
	}

public:
	Pulse(AudioUnit unit) : MusicDeviceBase(unit, 0, 2) { CreateElements(); }

	bool StreamFormatWritable(AudioUnitScope, AudioUnitElement) override { return !IsInitialized(); }
	bool CanScheduleParameters() const override { return false; }
	OSStatus GetInstrumentCount(UInt32& count) const override { count = 1; return noErr; }

	OSStatus HandleNoteOn(UInt8 channel, UInt8 note, UInt8 velocity, UInt32 frame) override { return queue(kFixtureEvent_NoteOn, note, velocity, frame, channel); }
	OSStatus HandleNoteOff(UInt8 channel, UInt8 note, UInt8 velocity, UInt32 frame) override { return queue(kFixtureEvent_NoteOff, note, velocity, frame, channel); }
	OSStatus HandleControlChange(UInt8 channel, UInt8 controller, UInt8 value, UInt32 frame) override { log(kFixtureEvent_Control, controller, value, frame, channel); return noErr; }
	OSStatus HandleProgramChange(UInt8 channel, UInt8 value) override { log(kFixtureEvent_Program, value, 0, 0, channel); return noErr; }
	OSStatus HandlePitchWheel(UInt8 channel, UInt8 low, UInt8 high, UInt32 frame) override { log(kFixtureEvent_PitchBend, low, high, frame, channel); return noErr; }
	OSStatus HandleResetAllControllers(UInt8) override { return noErr; }
	OSStatus HandleAllNotesOff(UInt8) override { m_held = 0; return noErr; }
	OSStatus HandleAllSoundOff(UInt8) override { m_held = 0; m_pendingCount = 0; return noErr; }

	OSStatus HandleSysEx(const UInt8* data, UInt32 length) override
	{
		if (!data || length < 2 || data[0] != 0xf0 || data[length - 1] != 0xf7)
			return kAudio_ParamError;
		UInt32 sum = 0;
		for (UInt32 i = 0; i < length; i++)
			sum += data[i];
		log(kFixtureEvent_SysEx, length, sum, 0, 0);
		return noErr;
	}

	OSStatus StartNote(MusicDeviceInstrumentID instrument, MusicDeviceGroupID group, NoteInstanceID* note, UInt32 offset, const MusicDeviceNoteParams& params) override
	{
		if (params.argCount < 2)
			return kAudio_ParamError;
		*note = m_nextNote++;
		return queue(kFixtureEvent_StartNote, UInt32(params.mPitch * 100), UInt32(params.mVelocity), offset, *note);
	}
	OSStatus StopNote(MusicDeviceGroupID group, NoteInstanceID note, UInt32 offset) override
	{
		if (note == 0 || note >= m_nextNote)
			return kAudioUnitErr_InvalidParameter;
		return queue(kFixtureEvent_StopNote, group, 0, offset, note);
	}

	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		m_held = m_pendingCount = 0;
		return MusicDeviceBase::Reset(scope, element);
	}

	OSStatus Render(AudioUnitRenderActionFlags&, const AudioTimeStamp&, UInt32 frames) override
	{
		for (UInt32 bus = 0; bus < 2; bus++)
		{
			AudioBufferList& list = GetOutput(bus)->PrepareBuffer(frames);
			for (UInt32 b = 0; b < list.mNumberBuffers; b++)
			{
				Float32* out = static_cast<Float32*>(list.mBuffers[b].mData);
				memset(out, 0, frames * sizeof(Float32));
				if (bus)
					continue;
				UInt32 held = m_held, next = 0;
				for (UInt32 i = 0; i < frames; i++)
				{
					for (; next < m_pendingCount && m_pending[next].offset <= i; next++)
					{
						const FixtureEvent& e = m_pending[next];
						if (e.kind == kFixtureEvent_NoteOn || e.kind == kFixtureEvent_StartNote)
						{
							out[i] += e.b / 128.0f;
							held++;
						}
						else if (held)
							held--;
					}
					out[i] += held * (1 / 1024.0f);
				}
				if (b + 1 == list.mNumberBuffers)
				{
					m_held = held;
					memmove(m_pending, m_pending + next, (m_pendingCount - next) * sizeof(FixtureEvent));
					m_pendingCount -= next;
				}
			}
		}
		return noErr;
	}

	OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32& size, Boolean& writable) override
	{
		if (id == kFixtureProperty_EventLog)
		{
			size = sizeof(FixtureEventLog);
			writable = true;
			return noErr;
		}
		return MusicDeviceBase::GetPropertyInfo(id, scope, element, size, writable);
	}
	OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void* data) override
	{
		if (id == kFixtureProperty_EventLog)
		{
			memcpy(data, &m_log, sizeof(m_log));
			return noErr;
		}
		return MusicDeviceBase::GetProperty(id, scope, element, data);
	}
	OSStatus SetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const void* data, UInt32 size) override
	{
		if (id == kFixtureProperty_EventLog)
		{
			m_log.count = 0;
			return noErr;
		}
		return MusicDeviceBase::SetProperty(id, scope, element, data, size);
	}
};
AUDIOCOMPONENT_ENTRY(AUMusicDeviceFactory, Pulse)

/* Broken ones. Each is an effect that is fine except for one thing. */
struct Broken : AUEffectBase, Counted
{
	Broken(AudioUnit unit) : AUEffectBase(unit) { CreateElements(); }
	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags&, const AudioBufferList& in, AudioBufferList& out, UInt32 frames) override
	{
		for (UInt32 b = 0; b < out.mNumberBuffers; b++)
			memmove(out.mBuffers[b].mData, in.mBuffers[b].mData, frames * sizeof(Float32));
		return noErr;
	}
};

struct NotANumber : Broken
{
	using Broken::Broken;
	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags&, const AudioBufferList&, AudioBufferList& out, UInt32 frames) override
	{
		static_cast<Float32*>(out.mBuffers[0].mData)[frames / 2] = std::numeric_limits<Float32>::quiet_NaN();
		return noErr;
	}
};
AUDIOCOMPONENT_ENTRY(AUBaseFactory, NotANumber)

struct RenderError : Broken
{
	using Broken::Broken;
	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags&, const AudioBufferList&, AudioBufferList&, UInt32) override { return kAudioUnitErr_InvalidFile; }
};
AUDIOCOMPONENT_ENTRY(AUBaseFactory, RenderError)

struct Crasher : Broken
{
	using Broken::Broken;
	OSStatus Initialize() override { *(volatile int*) 0 = 1; return noErr; }
};
AUDIOCOMPONENT_ENTRY(AUBaseFactory, Crasher)

struct Hanger : Broken
{
	using Broken::Broken;
	OSStatus Initialize() override { for (;;) sleep(1); }
};
AUDIOCOMPONENT_ENTRY(AUBaseFactory, Hanger)

struct InitFailure : Broken
{
	using Broken::Broken;
	OSStatus Initialize() override { return kAudioUnitErr_FailedInitialization; }
};
AUDIOCOMPONENT_ENTRY(AUBaseFactory, InitFailure)

struct Unauthorized : Broken
{
	using Broken::Broken;
	OSStatus Initialize() override { return kAudioUnitErr_Unauthorized; }
};
AUDIOCOMPONENT_ENTRY(AUBaseFactory, Unauthorized)

struct OpenFailure : Broken
{
	OpenFailure(AudioUnit unit) : Broken(unit) { throw OSStatus(kFixtureErr_Open); }
};
AUDIOCOMPONENT_ENTRY(AUBaseFactory, OpenFailure)

EXPORT void* NoInstanceFactory(const AudioComponentDescription*) { return nullptr; }
