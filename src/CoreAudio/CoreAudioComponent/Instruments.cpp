/*
 This file is part of Darling.

 Copyright (C) 2026 Lubos Dolezel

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

// AUSampler and DLSMusicDevice: play the regions of a SoundBank.

#include "MusicDeviceBase.h"
#include "SoundBank.h"
#include "UnitSupport.h"
#include <atomic>
#include <mutex>
#include <unistd.h>

#pragma GCC visibility push(hidden)
namespace {

enum { kVoices = 128, kSpareVoices = 16, kBlock = 32, kTaps = 8, kPhases = 512, kMaxEvents = 8192, kChannels = 16 };
const Float32 kSilentCB = 960;	// 96 dB below full

// Samples of a windowed sinc for reading between samples. Phase 0 reads samples as they are.
struct Interpolation
{
	Float32 taps[kPhases + 1][kTaps];
	Interpolation()
	{
		for (int p = 0; p <= kPhases; p++)
		{
			double sum = 0;
			for (int t = 0; t < kTaps; t++)
			{
				const double x = t - (kTaps / 2 - 1) - double(p) / kPhases, w = x / (kTaps / 2);
				const double v = x == 0 ? 1 : fabs(w) >= 1 || x == rint(x) ? 0 : sin(M_PI * x) / (M_PI * x) * (0.42 + 0.5 * cos(M_PI * w) + 0.08 * cos(2 * M_PI * w));
				taps[p][t] = v;
				sum += v;
			}
			for (Float32& v : taps[p])
				v /= sum;
		}
	}
};
const Interpolation& interpolation()
{
	static const Interpolation i;
	return i;
}

inline Float64 seconds(Float32 timecents) { return timecents <= -12000 ? 0 : std::exp2(std::min(timecents, 8000.f) / 1200); }
inline Float64 hertz(Float32 cents) { return 8.175798916 * std::exp2(cents / 1200); }
inline Float32 fromCB(Float32 cB) { return std::pow(10.0f, -cB / 200); }

struct Channel
{
	Float32 volume, expression, pan, modulation, pressure, bend, bendRange, tuning;	// controllers 0..1, bend -1..1, the rest in cents
	bool sustain, sostenuto;
	UInt8 bankMSB = 0, bankLSB = 0, program = 0, rpn[2];
	const Program* current = nullptr;

	void resetControllers()		// MMA RP-015
	{
		expression = 1;
		modulation = pressure = bend = 0;
		sustain = sostenuto = false;
		rpn[0] = rpn[1] = 127;
	}
	void reset()
	{
		resetControllers();
		volume = 100 / 127.f;
		pan = 0;
		bendRange = 200;
		tuning = 0;
	}
};

struct Envelope
{
	Float64 delay, attack, hold, decay, release;
	Float32 sustain;	// tenths of dB, or of a percent, below the top

	Envelope() {}
	Envelope(const Float32* g, int first, int key, int fromVelocity, int velocity)	// `first` is the delay; sorted as in SoundFont
	{
		delay = seconds(g[first]);
		attack = seconds(g[first + 1] + g[fromVelocity] * velocity / 127);
		hold = seconds(g[first + 2] + g[first + 6] * (60 - key));
		decay = seconds(g[first + 3] + g[first + 7] * (60 - key));
		sustain = std::max(0.f, g[first + 4]);
		release = seconds(g[first + 5]);
	}
	// What is below the top at a time after the attack
	Float32 below(Float64 t) const { return t <= hold ? 0 : decay <= 0 ? sustain : std::min<Float64>(sustain, (t - hold) / decay * 1000); }
};

struct Voice
{
	const Region* region = nullptr;
	const Sample* sample;
	UInt32 id;
	UInt8 channel;
	bool keyDown, sostenuto, released, dying;
	Float32 cents, gain, panBase;		// what doesn't change during the note
	Float64 position, step;
	bool wrapped;
	UInt64 age;							// frames since the start, in whole blocks
	UInt64 order;
	Float64 releasedAt;
	Float32 releaseFrom, modReleaseFrom;	// levels at the release, below the top
	UInt32 left;						// of the block
	Float32 level[2], slope[2];
	Envelope volume, mod;
	bool filtering;
	Float32 b0, b1, b2, a1, a2, z1, z2;

	bool active() const { return region; }
};

struct Event
{
	UInt32 frame, id;
	UInt8 status, channel, data1, data2;
	Float32 pitch, velocity;
	MusicDeviceInstrumentID instrument;
};

const std::vector<ParamSpec> kSamplerParams = {
	{ kAUSamplerParam_Gain, "Gain", kAudioUnitParameterUnit_Decibels, -90, 12, 0 },
	{ kAUSamplerParam_CoarseTuning, "Coarse Tuning", kAudioUnitParameterUnit_RelativeSemiTones, -24, 24, 0 },
	{ kAUSamplerParam_FineTuning, "Fine Tuning", kAudioUnitParameterUnit_Cents, -99, 99, 0 },
	{ kAUSamplerParam_Pan, "Pan", kAudioUnitParameterUnit_Generic, -100, 100, 0 },
};
const std::vector<ParamSpec> kSynthParams = {
	{ kMusicDeviceParam_Tuning, "Tuning", kAudioUnitParameterUnit_Cents, -1200, 1200, 0 },
	{ kMusicDeviceParam_Volume, "Volume", kAudioUnitParameterUnit_Decibels, -120, 40, 0 },
};

std::string pathOf(CFURLRef url)
{
	UInt8 path[PATH_MAX];
	return url && CFGetTypeID(url) == CFURLGetTypeID() && CFURLGetFileSystemRepresentation(url, true, path, sizeof(path)) ? reinterpret_cast<char*>(path) : "";
}

// Sounds that aren't where they were are looked for below the standard folders (TN2283)
std::string locate(const std::string& path)
{
	const size_t at = path.find("/Sounds/");
	if (access(path.c_str(), R_OK) && at != std::string::npos)
		for (std::string folder : { std::string(getenv("HOME") ?: "") + "/Library/Audio", std::string("/Library/Audio") })
			if (!access((folder + path.substr(at)).c_str(), R_OK))
				return folder + path.substr(at);
	return path;
}

class InstrumentUnit : public TableUnit<MusicDeviceBase>
{
public:
	InstrumentUnit(AudioComponentInstance instance, const std::vector<ParamSpec>& params, bool multiTimbral)
		: TableUnit(params, kNoPresets, instance, 0, 1, kChannels), m_multiTimbral(multiTimbral)
	{
		interpolation();
		m_events.reserve(kMaxEvents);
		for (Channel& c : m_channels)
			c.reset();
	}

	bool CanScheduleParameters() const override { return true; }
	bool StreamFormatWritable(AudioUnitScope, AudioUnitElement) override { return !IsInitialized(); }
	bool ValidFormat(AudioUnitScope, AudioUnitElement, const CAStreamBasicDescription& format) override { return isCanonicalFormat(format) && format.mChannelsPerFrame == 2; }
	UInt32 SupportedNumChannels(const AUChannelInfo** out) override
	{
		static const AUChannelInfo kInfo = { 0, 2 };
		if (out)
			*out = &kInfo;
		return 1;
	}

	OSStatus Initialize() override
	{
		if (!m_bank)
			setBank(defaultBank());
		silence();
		return noErr;
	}
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		silence();
		return MusicDeviceBase::Reset(scope, element);
	}

	// ------------------------------------------------------------ events

	OSStatus StartNote(MusicDeviceInstrumentID instrument, MusicDeviceGroupID group, NoteInstanceID* outID, UInt32 offset, const MusicDeviceNoteParams& params) override
	{
		if (!IsInitialized())
			return kAudioUnitErr_Uninitialized;
		if (group >= kChannels)
			return kAudioUnitErr_InvalidElement;
		if (params.argCount < 2 || !(params.mPitch >= 0 && params.mPitch < 128) || !(params.mVelocity >= 0 && params.mVelocity < 128))
			return kAudio_ParamError;
		Event e = { offset, UInt32(params.mPitch), 0x90, UInt8(group), 0, 0, params.mPitch, params.mVelocity, instrument };
		if (outID)
			e.id = *outID = m_nextID++;	// never what MIDI uses, which is the key
		return post(e);
	}
	OSStatus StopNote(MusicDeviceGroupID group, NoteInstanceID id, UInt32 offset) override
	{
		if (!IsInitialized())
			return kAudioUnitErr_Uninitialized;
		return group < kChannels ? post({ offset, id, 0x80, UInt8(group) }) : OSStatus(kAudioUnitErr_InvalidElement);
	}
	OSStatus HandleMidiEvent(UInt8 status, UInt8 channel, UInt8 data1, UInt8 data2, UInt32 offset) override
	{
		if (!IsInitialized())
			return kAudioUnitErr_Uninitialized;
		data1 &= 0x7F, data2 &= 0x7F;
		if (status == 0x90 && !data2)
			status = 0x80;
		if (status == 0xF0)
			return noErr;
		return post({ offset, data1, status, channel, data1, data2, Float32(data1), Float32(data2), kMusicNoteEvent_UseGroupInstrument });
	}
	OSStatus HandleSysEx(const UInt8* data, UInt32 length) override
	{
		static const UInt8 kSystemOn[] = { 0xF0, 0x7E, 0x7F, 0x09 };	// General MIDI
		if (length >= 6 && !memcmp(data, kSystemOn, sizeof(kSystemOn)))
			post({ 0, 0, 0xFF });
		return noErr;
	}
	// The group scope's parameters are the controllers of the MIDI channels
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		const OSStatus status = TableUnit::SetParameter(id, scope, element, value, offset);
		if (status != noErr || scope != kAudioUnitScope_Group || !IsInitialized() || element >= kChannels || !(value >= 0 && value < 16384))
			return status;
		const UInt32 v = value;
		if (id < 128)
			return HandleMidiEvent(0xB0, element, id, std::min<UInt32>(v, 127), offset);
		if (id == kAUGroupParameterID_PitchBend)
			return HandleMidiEvent(0xE0, element, v & 0x7F, v >> 7, offset);
		if (id == kAUGroupParameterID_ChannelPressure)
			return HandleMidiEvent(0xD0, element, std::min<UInt32>(v, 127), 0, offset);
		return noErr;
	}

	// ------------------------------------------------------------ properties

	OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32& size, Boolean& writable) override
	{
		size = sizeof(CFTypeRef);
		writable = true;
		switch (id)
		{
			case kMusicDeviceProperty_SoundBankURL: break;
			case kMusicDeviceProperty_BankName:
			case kMusicDeviceProperty_InstrumentName: writable = false; break;
			case kMusicDeviceProperty_InstrumentNumber: writable = false; size = 4; break;
			case kMusicDeviceProperty_StreamFromDisk:
			case kMusicDeviceProperty_UsesInternalReverb: size = 4; break;
			case kMusicDeviceProperty_SoundBankData:
				if (!m_multiTimbral)
					return kAudioUnitErr_InvalidProperty;
				break;
			case kAUSamplerProperty_LoadInstrument:
			case kAUSamplerProperty_LoadAudioFiles:
			case kAUSamplerProperty_BankAndPreset:
				if (m_multiTimbral)
					return kAudioUnitErr_InvalidProperty;
				if (id != kAUSamplerProperty_LoadAudioFiles)
					size = sizeof(AUSamplerInstrumentData);
				break;
			default:
				return MusicDeviceBase::GetPropertyInfo(id, scope, element, size, writable);
		}
		return scope == kAudioUnitScope_Global ? OSStatus(noErr) : OSStatus(kAudioUnitErr_InvalidScope);
	}
	OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void* out) override
	{
		const std::shared_ptr<SoundBank> bank = m_bank ? m_bank : SoundBank::sine();
		switch (id)
		{
			case kMusicDeviceProperty_SoundBankURL:
				if (m_source.paths.empty())
					return kAudioUnitErr_FileNotSpecified;
				*static_cast<CFURLRef*>(out) = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(m_source.paths[0].data()), m_source.paths[0].size(), false);
				return noErr;
			case kMusicDeviceProperty_BankName:
				*static_cast<CFStringRef*>(out) = text(bank->name);
				return noErr;
			case kMusicDeviceProperty_InstrumentNumber:
				if (element >= bank->programs.size())
					return kAudioUnitErr_InvalidElement;
				*static_cast<UInt32*>(out) = idOf(bank->programs[element]);
				return noErr;
			case kMusicDeviceProperty_InstrumentName:
				for (const Program& p : bank->programs)
					if (idOf(p) == element)
					{
						*static_cast<CFStringRef*>(out) = text(p.name);
						return noErr;
					}
				return kAudioUnitErr_InvalidElement;
			case kMusicDeviceProperty_StreamFromDisk:
			case kMusicDeviceProperty_UsesInternalReverb:
				*static_cast<UInt32*>(out) = 0;
				return noErr;
			case kMusicDeviceProperty_SoundBankData:
			case kAUSamplerProperty_LoadInstrument:
			case kAUSamplerProperty_LoadAudioFiles:
			case kAUSamplerProperty_BankAndPreset:
				return kAudioUnitErr_PropertyNotInUse;	// write only
		}
		return MusicDeviceBase::GetProperty(id, scope, element, out);
	}
	OSStatus SetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const void* data, UInt32 size) override
	{
		Source s;
		switch (id)
		{
			case kMusicDeviceProperty_SoundBankURL:
				if (size != sizeof(CFURLRef))
					return kAudioUnitErr_InvalidPropertyValue;
				s.type = kBank;
				s.paths.push_back(pathOf(*static_cast<const CFURLRef*>(data)));
				return changeSource(s, id);
			case kMusicDeviceProperty_SoundBankData:
			{
				if (!m_multiTimbral)
					return kAudioUnitErr_InvalidProperty;
				const CFDataRef d = size == sizeof(CFDataRef) ? *static_cast<const CFDataRef*>(data) : nullptr;
				if (!d || CFGetTypeID(d) != CFDataGetTypeID())
					return kAudioUnitErr_InvalidPropertyValue;
				std::shared_ptr<SoundBank> bank;
				const OSStatus status = SoundBank::parse(std::vector<UInt8>(CFDataGetBytePtr(d), CFDataGetBytePtr(d) + CFDataGetLength(d)), nullptr, bank);
				if (status != noErr)
					return status;
				m_source = s;
				setBank(bank);
				PropertyChanged(kMusicDeviceProperty_InstrumentCount, kAudioUnitScope_Global, 0);
				return noErr;
			}
			case kMusicDeviceProperty_StreamFromDisk:	// everything is held in memory, there is no reverberator
			case kMusicDeviceProperty_UsesInternalReverb:
				return size == 4 && !*static_cast<const UInt32*>(data) ? OSStatus(noErr) : OSStatus(kAudioUnitErr_InvalidPropertyValue);
			case kAUSamplerProperty_LoadAudioFiles:
			{
				if (m_multiTimbral)
					return kAudioUnitErr_InvalidProperty;
				const CFArrayRef urls = size == sizeof(CFArrayRef) ? *static_cast<const CFArrayRef*>(data) : nullptr;
				if (!urls || CFGetTypeID(urls) != CFArrayGetTypeID() || !CFArrayGetCount(urls))
					return kAudioUnitErr_InvalidPropertyValue;
				s.type = kAudioFiles;
				for (CFIndex i = 0; i < CFArrayGetCount(urls); i++)
					s.paths.push_back(pathOf(static_cast<CFURLRef>(CFArrayGetValueAtIndex(urls, i))));
				return changeSource(s, id);
			}
			case kAUSamplerProperty_BankAndPreset:
			case kAUSamplerProperty_LoadInstrument:
			{
				if (m_multiTimbral)
					return kAudioUnitErr_InvalidProperty;
				if (size != sizeof(AUSamplerInstrumentData))
					return kAudioUnitErr_InvalidPropertyValue;
				if (id == kAUSamplerProperty_BankAndPreset)
				{
					const AUSamplerBankPresetData& d = *static_cast<const AUSamplerBankPresetData*>(data);
					s = { kPreset, { pathOf(d.bankURL) }, { d.bankMSB, d.bankLSB, d.presetID } };
					return changeSource(s, id);
				}
				const AUSamplerInstrumentData& d = *static_cast<const AUSamplerInstrumentData*>(data);
				s = { kPreset, { pathOf(d.fileURL) }, { d.bankMSB, d.bankLSB, d.presetID } };
				if (d.instrumentType == kInstrumentType_AUPreset)
					return loadPresetFile(d.fileURL);
				if (d.instrumentType == kInstrumentType_Audiofile)
					s.type = kAudioFiles;
				else if (d.instrumentType != kInstrumentType_DLSPreset)
					return kAudioUnitErr_UnknownFileType;	// EXS24 files are not documented
				return changeSource(s, id);
			}
		}
		return MusicDeviceBase::SetProperty(id, scope, element, data, size);
	}
	OSStatus GetInstrumentCount(UInt32& count) const override
	{
		count = m_bank ? m_bank->programs.size() : 1;
		return noErr;
	}

	// ------------------------------------------------------------ state

	OSStatus SaveState(CFPropertyListRef* out) override
	{
		const OSStatus status = MusicDeviceBase::SaveState(out);
		if (status != noErr || m_source.type == kNone)
			return status;
		CFMutableDictionaryRef dict = static_cast<CFMutableDictionaryRef>(const_cast<void*>(*out));
		const SInt32 numbers[] = { m_source.type, m_source.choice.msb, m_source.choice.lsb, m_source.choice.number };
		CFMutableDictionaryRef d = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		for (int i = 0; i < 4; i++)
		{
			CFNumberRef n = CFNumberCreate(nullptr, kCFNumberSInt32Type, &numbers[i]);
			CFDictionarySetValue(d, kSourceKeys[i], n);
			CFRelease(n);
		}
		CFDictionarySetValue(dict, kSourceKey, d);
		CFRelease(d);
		// Where hosts look for the files a preset depends on, and correct what has moved
		CFMutableDictionaryRef files = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		for (size_t i = 0; i < m_source.paths.size(); i++)
		{
			CFStringRef key = CFStringCreateWithFormat(nullptr, nullptr, CFSTR("file%zu"), i), path = CFStringCreateWithFileSystemRepresentation(nullptr, m_source.paths[i].c_str());
			CFDictionarySetValue(files, key, path);
			CFRelease(key);
			CFRelease(path);
		}
		CFDictionarySetValue(dict, CFSTR(kAUPresetExternalFileRefs), files);
		CFRelease(files);
		return noErr;
	}
	OSStatus RestoreState(CFPropertyListRef state) override
	{
		const OSStatus status = MusicDeviceBase::RestoreState(state);
		if (status != noErr)
			return status;
		const CFDictionaryRef dict = static_cast<CFDictionaryRef>(state);
		auto dictionary = [&](CFStringRef key) {
			CFTypeRef v = CFDictionaryGetValue(dict, key);
			return v && CFGetTypeID(v) == CFDictionaryGetTypeID() ? static_cast<CFDictionaryRef>(v) : nullptr;
		};
		const CFDictionaryRef d = dictionary(kSourceKey), files = dictionary(CFSTR(kAUPresetExternalFileRefs));
		if (!d)
		{
			m_source = Source();
			setBank(IsInitialized() ? defaultBank() : nullptr);
			return files ? OSStatus(kAudioUnitErr_InvalidPropertyValue) : OSStatus(noErr);	// it has an instrument that can't be read
		}
		SInt32 numbers[4] = {};
		for (int i = 0; i < 4; i++)
		{
			CFTypeRef n = CFDictionaryGetValue(d, kSourceKeys[i]);
			if (n && CFGetTypeID(n) == CFNumberGetTypeID())
				CFNumberGetValue(static_cast<CFNumberRef>(n), kCFNumberSInt32Type, &numbers[i]);
		}
		Source s;
		if (numbers[0] <= kNone || numbers[0] > kAudioFiles)
			return kAudioUnitErr_InvalidPropertyValue;
		s.type = SourceType(numbers[0]);
		s.choice = { UInt8(numbers[1]), UInt8(numbers[2]), UInt8(numbers[3]) };
		for (CFIndex i = 0; files && i < CFDictionaryGetCount(files); i++)
		{
			CFStringRef key = CFStringCreateWithFormat(nullptr, nullptr, CFSTR("file%ld"), long(i));
			CFTypeRef path = CFDictionaryGetValue(files, key);
			CFRelease(key);
			char buffer[PATH_MAX];
			if (path && CFGetTypeID(path) == CFStringGetTypeID() && CFStringGetFileSystemRepresentation(static_cast<CFStringRef>(path), buffer, sizeof(buffer)))
				s.paths.push_back(buffer);
		}
		const OSStatus loaded = changeSource(s, kMusicDeviceProperty_SoundBankURL);
		if (loaded != noErr)
		{
			// Silent rather than something else, and still remembered: saving again must not lose it
			m_source = s;
			setBank(std::make_shared<SoundBank>());
		}
		return loaded;
	}

	// ------------------------------------------------------------ sound

	OSStatus Render(AudioUnitRenderActionFlags& flags, const AudioTimeStamp&, UInt32 frames) override
	{
		AudioBufferList& list = GetOutput(0)->PrepareBuffer(frames);
		m_out[0] = static_cast<Float32*>(list.mBuffers[0].mData);
		m_out[1] = static_cast<Float32*>(list.mBuffers[1].mData);
		memset(m_out[0], 0, frames * 4);
		memset(m_out[1], 0, frames * 4);
		m_rate = GetOutput(0)->GetStreamFormat().mSampleRate;

		// ponytail: held for the whole cycle, so events from other threads wait for up to one.
		// The renderer itself only ever waits for a few assignments.
		std::lock_guard<std::mutex> l(m_lock);
		m_nextEvent = 0;
		const OSStatus status = mParamList.empty() ? processPiece(nullptr, 0, frames, frames) : ProcessForScheduledParams(mParamList, frames, nullptr);
		m_events.erase(m_events.begin(), m_events.begin() + m_nextEvent);
		for (Event& e : m_events)
			e.frame -= frames;
		return status;
	}

protected:
	OSStatus processPiece(void*, UInt32 start, UInt32 frames, UInt32) override
	{
		m_master.gain = fromDB(param(m_multiTimbral ? UInt32(kMusicDeviceParam_Volume) : UInt32(kAUSamplerParam_Gain)));
		m_master.cents = m_multiTimbral ? param(kMusicDeviceParam_Tuning) : 100 * param(kAUSamplerParam_CoarseTuning) + param(kAUSamplerParam_FineTuning);
		m_master.pan = m_multiTimbral ? 0 : 5 * param(kAUSamplerParam_Pan);
		for (UInt32 at = start, end = start + frames; at < end;)
		{
			while (m_nextEvent < m_events.size() && m_events[m_nextEvent].frame <= at)
				perform(m_events[m_nextEvent++]);
			const UInt32 until = m_nextEvent < m_events.size() ? std::min(end, m_events[m_nextEvent].frame) : end;
			for (Voice& v : m_voices)
				if (v.active())
					play(v, at, until - at);
			at = until;
		}
		return noErr;
	}

private:
	enum SourceType { kNone, kBank, kPreset, kAudioFiles };
	struct Source
	{
		SourceType type = kNone;
		std::vector<std::string> paths;
		SoundBank::Choice choice = {};
	};
	const CFStringRef kSourceKey = CFSTR("instrument-source");
	const CFStringRef kSourceKeys[4] = { CFSTR("kind"), CFSTR("bank-msb"), CFSTR("bank-lsb"), CFSTR("program") };

	static CFStringRef text(const std::string& s) { return makeString(s.c_str()) ?: CFStringCreateWithCString(nullptr, s.c_str(), kCFStringEncodingISOLatin1); }
	static UInt32 idOf(const Program& p) { return UInt32(p.drums ? kAUSampler_DefaultPercussionBankMSB : p.msb) << 16 | UInt32(p.lsb) << 8 | p.number; }

	std::shared_ptr<SoundBank> defaultBank() const
	{
		std::shared_ptr<SoundBank> bank;
		if (m_multiTimbral)
			// macOS has a bank of its own. In its place the one that the Linux system offers, if any.
			for (const char* path : { "/Library/Audio/Sounds/Banks/default.sf2", "/Library/Audio/Sounds/Banks/default.dls",
					"/Volumes/SystemRoot/usr/share/sounds/sf2/default-GM.sf2", "/Volumes/SystemRoot/usr/share/soundfonts/default.sf2",
					"/Volumes/SystemRoot/usr/share/sounds/sf2/FluidR3_GM.sf2", "/Volumes/SystemRoot/usr/share/soundfonts/FluidR3_GM.sf2" })
				if (!access(path, R_OK) && SoundBank::load(path, nullptr, bank) == noErr)
					return bank;
		return SoundBank::sine();
	}

	OSStatus changeSource(Source s, AudioUnitPropertyID property)
	{
		if (s.paths.empty() || s.paths[0].empty())
			return kAudioUnitErr_FileNotSpecified;
		for (std::string& p : s.paths)
			p = locate(p);
		std::shared_ptr<SoundBank> bank;
		const OSStatus status = s.type == kAudioFiles ? SoundBank::loadAudioFiles(s.paths, bank) : SoundBank::load(s.paths[0], s.type == kPreset ? &s.choice : nullptr, bank);
		if (status != noErr)
			return status;	// what was there stays
		m_source = s;
		setBank(bank);
		PropertyChanged(property, kAudioUnitScope_Global, 0);
		PropertyChanged(kMusicDeviceProperty_InstrumentCount, kAudioUnitScope_Global, 0);
		return noErr;
	}
	OSStatus loadPresetFile(CFURLRef url)
	{
		CFReadStreamRef stream = pathOf(url).empty() ? nullptr : CFReadStreamCreateWithFile(nullptr, url);
		CFPropertyListRef state = stream && CFReadStreamOpen(stream) ? CFPropertyListCreateWithStream(nullptr, stream, 0, kCFPropertyListImmutable, nullptr, nullptr) : nullptr;
		if (stream)
			CFRelease(stream);
		const OSStatus status = state && CFGetTypeID(state) == CFDictionaryGetTypeID() ? RestoreState(state) : OSStatus(kAudioUnitErr_InvalidFile);
		if (state)
			CFRelease(state);
		return status;
	}
	void setBank(std::shared_ptr<SoundBank> bank)
	{
		{
			std::lock_guard<std::mutex> l(m_lock);
			for (Voice& v : m_voices)
				v.region = nullptr;		// they play parts of the old one
			m_bank.swap(bank);
			for (int c = 0; c < kChannels; c++)
				chooseProgram(c);
		}
	}	// the old one is freed here, without the lock
	void silence()
	{
		std::lock_guard<std::mutex> l(m_lock);
		m_events.clear();
		for (Voice& v : m_voices)
			v.region = nullptr;
		for (Channel& c : m_channels)
			c.reset();
	}

	OSStatus post(Event e)
	{
		e.frame &= kMusicDeviceSampleFrameMask_SampleOffset;
		std::lock_guard<std::mutex> l(m_lock);
		if (m_events.size() == m_events.capacity())
			return kAudioUnitErr_CannotDoInCurrentContext;	// nobody renders
		m_events.insert(std::upper_bound(m_events.begin(), m_events.end(), e, [](const Event& a, const Event& b) { return a.frame < b.frame; }), e);
		return noErr;
	}

	void chooseProgram(int channel)
	{
		Channel& c = m_channels[channel];
		c.current = !m_bank ? nullptr : m_multiTimbral ? m_bank->find(c.bankMSB, c.bankLSB, c.program, channel == 9)
				: m_bank->programs.empty() ? nullptr : &m_bank->programs[0];
	}

	void perform(const Event& e)
	{
		Channel& c = m_channels[e.channel & 0xF];
		switch (e.status)
		{
			case 0x90:
				start(e, c);
				break;
			case 0x80:
				for (Voice& v : m_voices)
					if (v.active() && v.id == e.id && v.channel == e.channel && v.keyDown)
					{
						v.keyDown = false;
						if (!c.sustain && !v.sostenuto)
							release(v);
					}
				break;
			case 0xB0:
				control(e.channel, c, e.data1, e.data2);
				break;
			case 0xC0:
				c.program = e.data1;
				chooseProgram(e.channel);
				break;
			case 0xD0:
				c.pressure = e.data1 / 127.f;
				break;
			case 0xE0:
				c.bend = ((e.data2 << 7 | e.data1) - 8192) / 8192.f;
				break;
			case 0xFF:
				for (Voice& v : m_voices)
					v.region = nullptr;
				for (int i = 0; i < kChannels; i++)
				{
					m_channels[i].reset();
					m_channels[i].bankMSB = m_channels[i].bankLSB = m_channels[i].program = 0;
					chooseProgram(i);
				}
				break;
		}
	}
	void control(UInt8 channel, Channel& c, UInt8 number, UInt8 value)
	{
		const Float32 v = value / 127.f;
		switch (number)
		{
			case 0: c.bankMSB = value; break;
			case 32: c.bankLSB = value; break;
			case 1: c.modulation = v; break;
			case 7: c.volume = v; break;
			case 11: c.expression = v; break;
			case 10: c.pan = value == 64 ? 0 : (v * 2 - 1) * 500; break;
			case 100: c.rpn[0] = value; break;
			case 101: c.rpn[1] = value; break;
			case 98: case 99: c.rpn[0] = c.rpn[1] = 127; break;	// parameters of one maker
			case 6:
				if (c.rpn[1] == 0)
				{
					if (c.rpn[0] == 0)
						c.bendRange = 100 * value;
					else if (c.rpn[0] == 1)
						c.tuning = std::floor(c.tuning / 100) * 100 + (value - 64) * 100 / 64.f;
					else if (c.rpn[0] == 2)
						c.tuning = (value - 64) * 100;
				}
				break;
			case 38:
				if (c.rpn[1] == 0 && c.rpn[0] == 0)
					c.bendRange = std::floor(c.bendRange / 100) * 100 + value;
				break;
			case 64:
				c.sustain = value >= 64;
				releaseUnheld(channel, c);
				break;
			case 66:
				if (value >= 64 && !c.sostenuto)
					for (Voice& x : m_voices)
						if (x.active() && x.channel == channel && x.keyDown)
							x.sostenuto = true;
				c.sostenuto = value >= 64;
				if (!c.sostenuto)
					for (Voice& x : m_voices)
						if (x.channel == channel)
							x.sostenuto = false;
				releaseUnheld(channel, c);
				break;
			case 120:
				for (Voice& x : m_voices)
					if (x.active() && x.channel == channel)
						x.dying = true;
				break;
			case 121:
				c.resetControllers();
				for (Voice& x : m_voices)
					if (x.channel == channel)
						x.sostenuto = false;
				releaseUnheld(channel, c);
				break;
			case 123: case 124: case 125: case 126: case 127:
				for (Voice& x : m_voices)
					if (x.channel == channel)
						x.keyDown = false;
				releaseUnheld(channel, c);
				break;
		}
	}
	void releaseUnheld(UInt8 channel, const Channel& c)
	{
		if (c.sustain)
			return;
		for (Voice& v : m_voices)
			if (v.active() && v.channel == channel && !v.keyDown && !v.sostenuto)
				release(v);
	}
	void release(Voice& v)
	{
		if (v.released)
			return;
		v.released = true;
		v.releasedAt = v.age / m_rate;
		const Float64 t = v.releasedAt - v.volume.delay, m = v.releasedAt - v.mod.delay;
		v.releaseFrom = t < 0 ? kSilentCB : t < v.volume.attack ? -200 * std::log10(std::max(1e-5, t / v.volume.attack)) : v.volume.below(t - v.volume.attack);
		v.modReleaseFrom = m < 0 ? 1000 : m < v.mod.attack ? 1000 * (1 - m / v.mod.attack) : v.mod.below(m - v.mod.attack);
	}

	Voice* freeVoice()
	{
		Voice *free = nullptr, *oldest = nullptr;
		int playing = 0;
		for (Voice& v : m_voices)
		{
			if (!v.active())
			{
				free = &v;
				continue;
			}
			if (v.dying)
				continue;
			playing++;
			// released ones go first, then by age
			if (!oldest || std::make_pair(!v.released, v.order) < std::make_pair(!oldest->released, oldest->order))
				oldest = &v;
		}
		if (playing >= kVoices)
			oldest->dying = true;
		return free ? free : oldest;
	}
	void start(const Event& e, const Channel& c)
	{
		const Program* program = c.current;
		if (e.instrument != UInt32(kMusicNoteEvent_UseGroupInstrument) && m_multiTimbral && m_bank)
			if (const Program* p = m_bank->exact(e.instrument >> 16 & 0x7F, e.instrument >> 8 & 0x7F, e.instrument & 0x7F))
				program = p;
		if (!program)
			return;
		const int key = std::min(127, int(e.pitch + 0.5f)), velocity = std::max(1, int(e.velocity + 0.5f));
		const UInt64 order = ++m_order;
		for (const Region& r : program->regions)
		{
			if (key < r.keyLow || key > r.keyHigh || velocity < r.velocityLow || velocity > r.velocityHigh)
				continue;
			if (const int exclusive = r.gen[kExclusiveClass])
				for (Voice& v : m_voices)
					if (v.active() && v.order != order && v.channel == e.channel && v.region->gen[kExclusiveClass] == exclusive)
						v.dying = true;
			const Float32* g = r.gen;
			const int soundingKey = g[kKeynum] >= 0 ? g[kKeynum] : key;
			const Float32 pitch = g[kKeynum] >= 0 ? g[kKeynum] : e.pitch, strength = g[kVelocity] >= 0 ? std::max(1.f, g[kVelocity]) : std::max(1.f, e.velocity);
			Voice& v = *freeVoice();
			v.region = &r;
			v.sample = r.sample.get();
			v.id = e.id;
			v.channel = e.channel;
			v.keyDown = true;
			v.sostenuto = v.released = v.dying = v.wrapped = false;
			v.order = order;
			v.cents = (pitch - g[kRootKey]) * g[kScaleTuning] + 100 * g[kCoarseTune] + g[kFineTune];
			v.gain = fromCB(g[kAttenuation]) * (strength / 127) * (strength / 127);
			v.panBase = g[kPan];
			v.position = r.start;
			v.age = 0;
			v.left = 0;
			v.volume = Envelope(g, kVolEnvDelay, soundingKey, kVelocityToVolEnvAttack, strength);
			v.mod = Envelope(g, kModEnvDelay, soundingKey, kVelocityToModEnvAttack, strength);
			v.filtering = g[kFilterCutoff] < 13500 || g[kModEnvToFilter] || g[kModLfoToFilter];
			v.z1 = v.z2 = 0;
			levels(v, 0, v.level);
		}
	}

	static Float32 triangle(Float64 t, Float32 delay, Float32 frequency)
	{
		t -= seconds(delay);
		if (t <= 0)
			return 0;
		const Float64 p = t * hertz(frequency) + 0.25;
		return 1 - 4 * std::fabs(p - std::floor(p) - 0.5);
	}
	void levels(const Voice& v, Float64 t, Float32 out[2])
	{
		Float32 level;
		if (v.released)
		{
			const Float32 below = v.releaseFrom + (v.volume.release > 0 ? (t - v.releasedAt) / v.volume.release * 1000 : 1000);
			level = below >= kSilentCB ? 0 : fromCB(below);
		}
		else
		{
			const Float64 e = t - v.volume.delay;
			level = e < 0 ? 0 : e < v.volume.attack ? e / v.volume.attack : fromCB(v.volume.below(e - v.volume.attack));
			if (e >= v.volume.attack && v.volume.below(e - v.volume.attack) >= kSilentCB)
				level = 0;
		}
		const Channel& c = m_channels[v.channel];
		const Float32* g = v.region->gen;
		if (g[kModLfoToVolume])
			level *= fromCB(-g[kModLfoToVolume] * triangle(t, g[kModLfoDelay], g[kModLfoFrequency]));
		level *= v.gain * m_master.gain * c.volume * c.volume * c.expression * c.expression;
		if (v.dying)
			level = 0;
		const Float32 pan = std::max(-500.f, std::min(500.f, v.panBase + c.pan + m_master.pan));
		out[0] = pan >= 500 ? 0 : level * std::cos((pan + 500) / 1000 * Float32(M_PI_2));
		out[1] = pan <= -500 ? 0 : level * std::sin((pan + 500) / 1000 * Float32(M_PI_2));
	}
	// Works out the next kBlock frames. They are counted from the start of the note, which is
	// why the result does not depend on how the host cuts the time into slices.
	bool nextBlock(Voice& v)
	{
		const Float64 t = v.age / m_rate, next = (v.age + kBlock) / m_rate;
		const Channel& c = m_channels[v.channel];
		const Float32* g = v.region->gen;
		if (v.age && !v.level[0] && !v.level[1])
		{
			const bool over = v.dying || (v.released && v.releaseFrom + (v.volume.release > 0 ? (t - v.releasedAt) / v.volume.release * 1000 : 1000) >= kSilentCB)
					|| (t > v.volume.delay + v.volume.attack && !v.released && v.volume.below(t - v.volume.delay - v.volume.attack) >= kSilentCB);
			if (over)
				return false;
		}
		Float32 target[2];
		levels(v, next, target);
		for (int i = 0; i < 2; i++)
			v.slope[i] = (target[i] - v.level[i]) / kBlock;

		Float32 below;
		if (v.released)
			below = std::min<Float64>(1000, v.modReleaseFrom + (v.mod.release > 0 ? (t - v.releasedAt) / v.mod.release * 1000 : 1000));
		else
		{
			const Float64 e = t - v.mod.delay;
			below = e < 0 ? 1000 : e < v.mod.attack ? 1000 * (1 - e / v.mod.attack) : v.mod.below(e - v.mod.attack);
		}
		const Float32 mod = 1 - below / 1000;
		const Float32 modLfo = g[kModLfoToPitch] || g[kModLfoToFilter] ? triangle(t, g[kModLfoDelay], g[kModLfoFrequency]) : 0;
		const Float32 vibrato = g[kVibLfoToPitch] + 50 * (c.modulation + c.pressure);	// default modulators
		Float32 cents = v.cents + m_master.cents + c.tuning + c.bend * c.bendRange + g[kModEnvToPitch] * mod + g[kModLfoToPitch] * modLfo;
		if (vibrato)
			cents += vibrato * triangle(t, g[kVibLfoDelay], g[kVibLfoFrequency]);
		v.step = std::exp2(std::min(cents, 12000.f) / 1200.0) * v.sample->rate / m_rate;

		if (v.filtering)
		{
			const Float32 cutoff = std::max(1500.f, std::min(13500.f, g[kFilterCutoff] + g[kModEnvToFilter] * mod + g[kModLfoToFilter] * modLfo));
			const Float64 w = 2 * M_PI * std::min(hertz(cutoff), 0.45 * m_rate) / m_rate;
			const Float64 q = std::pow(10, (std::max(0.f, std::min(960.f, g[kFilterQ])) / 10 - 3.01) / 20);	// 0 dB: no peak
			const Float64 alpha = std::sin(w) / (2 * q), a0 = 1 + alpha;
			v.b1 = (1 - std::cos(w)) / a0;
			v.b0 = v.b2 = v.b1 / 2;
			v.a1 = -2 * std::cos(w) / a0;
			v.a2 = (1 - alpha) / a0;
		}
		v.age += kBlock;
		v.left = kBlock;
		return true;
	}
	void play(Voice& v, UInt32 at, UInt32 frames)
	{
		const Region& r = *v.region;
		const Float32* data = v.sample->data.data();
		const Interpolation& table = interpolation();
		const Float64 loopLength = Float64(r.loopEnd) - r.loopStart;
		while (frames)
		{
			if (!v.left && !nextBlock(v))
			{
				v.region = nullptr;
				return;
			}
			const UInt32 n = std::min(frames, v.left);
			for (UInt32 i = 0; i < n; i++)
			{
				const bool looping = r.loop == kLoop || (r.loop == kLoopUntilRelease && !v.released);
				if (looping && v.position >= r.loopEnd)
				{
					v.position -= loopLength * std::floor((v.position - r.loopStart) / loopLength);
					v.wrapped = true;
				}
				const SInt64 whole = v.position;
				if (!looping && whole >= r.end)
				{
					v.region = nullptr;
					return;
				}
				const Float32 phase = Float32(v.position - whole) * kPhases;
				const int p = phase;
				const Float32 part = phase - p, *a = table.taps[p], *b = table.taps[p + 1];
				SInt64 first = whole - (kTaps / 2 - 1);
				Float32 x = 0;
				if (first >= SInt64(v.wrapped ? r.loopStart : r.start) && first + kTaps <= SInt64(looping ? r.loopEnd : r.end))
					for (int k = 0; k < kTaps; k++)
						x += data[first + k] * (a[k] + part * (b[k] - a[k]));
				else
					for (int k = 0; k < kTaps; k++)
					{
						SInt64 s = first + k;
						if (looping && s >= SInt64(r.loopEnd))
							s = r.loopStart + (s - r.loopStart) % (r.loopEnd - r.loopStart);
						else if (v.wrapped && s < SInt64(r.loopStart))
							s = r.loopEnd - 1 - (r.loopStart - 1 - s) % (r.loopEnd - r.loopStart);
						if (s >= SInt64(r.start) && s < SInt64(r.end))
							x += data[s] * (a[k] + part * (b[k] - a[k]));
					}
				v.position += v.step;
				if (v.filtering)
				{
					const Float32 y = v.b0 * x + v.z1;
					v.z1 = v.b1 * x - v.a1 * y + v.z2;
					v.z2 = v.b2 * x - v.a2 * y;
					x = y;
				}
				m_out[0][at + i] += x * v.level[0];
				m_out[1][at + i] += x * v.level[1];
				v.level[0] += v.slope[0];
				v.level[1] += v.slope[1];
			}
			v.left -= n;
			at += n;
			frames -= n;
			if (!v.left)
				levels(v, v.age / m_rate, v.level);		// no rounding errors add up
		}
	}

	const bool m_multiTimbral;
	std::mutex m_lock;		// for all below but the source
	std::shared_ptr<SoundBank> m_bank;
	Voice m_voices[kVoices + kSpareVoices];
	Channel m_channels[kChannels];
	std::vector<Event> m_events;	// by frame
	size_t m_nextEvent = 0;
	UInt64 m_order = 0;
	std::atomic<NoteInstanceID> m_nextID { 256 };
	Source m_source;
	Float32* m_out[2];
	Float64 m_rate = 44100;
	struct { Float32 gain, cents, pan; } m_master = { 1, 0, 0 };
};

}

class SamplerUnit : public InstrumentUnit
{
public:
	SamplerUnit(AudioComponentInstance instance) : InstrumentUnit(instance, kSamplerParams, false) {}
};
class SynthUnit : public InstrumentUnit
{
public:
	SynthUnit(AudioComponentInstance instance) : InstrumentUnit(instance, kSynthParams, true) {}
};
#pragma GCC visibility pop

#pragma GCC visibility push(default)
AUDIOCOMPONENT_ENTRY(AUMusicDeviceFactory, SamplerUnit)
AUDIOCOMPONENT_ENTRY(AUMusicDeviceFactory, SynthUnit)
#pragma GCC visibility pop
