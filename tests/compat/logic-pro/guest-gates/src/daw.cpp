/* LINK: AudioToolbox CoreAudio CoreFoundation cxx */
/* A small workstation built on the public frameworks: audio and MIDI tracks with regions, fades,
 * automation, instruments, effects and latency compensation, in a project that is a folder with a
 * property list, a MIDI file and media. Its workflows are what a real one needs from the system:
 * record, edit, mix, save, open, bounce. Everything is compared with samples computed here. */
#include "auhelpers.h"
#include <CoreAudio/CoreAudio.h>
#include <CoreAudio/HostTime.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

static const double kRate = 48000;
typedef std::vector<Float32> Samples;
struct Stereo { Samples data[2]; Samples& operator[](size_t c) { return data[c]; } const Samples& operator[](size_t c) const { return data[c]; } };

/* ------------------------------------------------------------------ Core Foundation, shortened */
template <typename T> struct Ref
{
	T ref;
	Ref(T r = nullptr) : ref(r) {}
	Ref(const Ref& o) : ref(o.ref) { if (ref) CFRetain(ref); }
	Ref& operator=(Ref o) { std::swap(ref, o.ref); return *this; }
	~Ref() { if (ref) CFRelease(ref); }
	operator T() const { return ref; }
};
typedef Ref<CFMutableDictionaryRef> Dict;
typedef Ref<CFMutableArrayRef> Array;
static Dict dict() { return CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks); }
static Array array() { return CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks); }
static Ref<CFStringRef> string(const std::string& s) { return CFStringCreateWithCString(NULL, s.c_str(), kCFStringEncodingUTF8); }
static Ref<CFURLRef> url(const std::string& s) { return CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*) s.data(), s.size(), false); }
static void put(CFMutableDictionaryRef d, const char* key, CFTypeRef v) { if (v) CFDictionarySetValue(d, string(key), v); }
static void put(CFMutableDictionaryRef d, const char* key, double v) { put(d, key, Ref<CFNumberRef>(CFNumberCreate(NULL, kCFNumberDoubleType, &v))); }
static double number(CFDictionaryRef d, const char* key)
{
	double v = 0;
	CFTypeRef n = CFDictionaryGetValue(d, string(key));
	if (n && CFGetTypeID(n) == CFNumberGetTypeID()) CFNumberGetValue((CFNumberRef) n, kCFNumberDoubleType, &v);
	return v;
}
static std::string text(CFDictionaryRef d, const char* key)
{
	char buffer[1024] = "";
	CFTypeRef s = CFDictionaryGetValue(d, string(key));
	if (s && CFGetTypeID(s) == CFStringGetTypeID()) CFStringGetCString((CFStringRef) s, buffer, sizeof(buffer), kCFStringEncodingUTF8);
	return buffer;
}

/* ------------------------------------------------------------------------------- Files of sound */
static void writeSound(const std::string& path, AudioFileTypeID type, int bits, const Stereo& s, double rate = kRate)
{
	AudioStreamBasicDescription file = {}, client = floatFormat(rate, 2);
	file.mSampleRate = rate; file.mFormatID = kAudioFormatLinearPCM; file.mChannelsPerFrame = 2; file.mFramesPerPacket = 1; file.mBitsPerChannel = bits;
	file.mBytesPerFrame = file.mBytesPerPacket = bits / 4;
	file.mFormatFlags = kAudioFormatFlagIsPacked | (bits == 32 ? kAudioFormatFlagIsFloat : kAudioFormatFlagIsSignedInteger) | (type == kAudioFileAIFFType ? kAudioFormatFlagIsBigEndian : 0);
	ExtAudioFileRef f = NULL;
	CHECK_EQ(ExtAudioFileCreateWithURL(url(path), type, &file, NULL, kAudioFileFlags_EraseFile, &f), noErr);
	CHECK_EQ(ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientDataFormat, sizeof(client), &client), noErr);
	Buffers b(2, s[0].size()); b[0] = s[0]; b[1] = s[1];
	CHECK_EQ(ExtAudioFileWrite(f, s[0].size(), b.list()), noErr);
	CHECK_EQ(ExtAudioFileDispose(f), noErr);
}
static bool readSound(const std::string& path, Stereo& out)
{
	ExtAudioFileRef f = NULL;
	if (ExtAudioFileOpenURL(url(path), &f) != noErr)
		return false;
	const AudioStreamBasicDescription client = floatFormat(kRate, 2);
	CHECK_EQ(ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientDataFormat, sizeof(client), &client), noErr);
	Buffers b(2, 32768);
	out[0].clear(); out[1].clear();
	for (;;)
	{
		UInt32 frames = 32768;
		CHECK_EQ(ExtAudioFileRead(f, &frames, b.list()), noErr);
		if (!frames) break;
		for (int c = 0; c < 2; c++) out[c].insert(out[c].end(), b[c].begin(), b[c].begin() + frames);
	}
	ExtAudioFileDispose(f);
	return true;
}

/* ---------------------------------------------------------------------------------- The project */
struct Unit { OSType type = 0, subtype = 0; Ref<CFPropertyListRef> state; };
struct Region { std::string file; SInt64 start = 0, offset = 0, length = 0, fadeIn = 0, fadeOut = 0; double gain = 1; };
struct Note { double beat, length; int key, velocity; };
struct Track
{
	std::string name;
	std::vector<Region> regions;			// an audio track
	Unit instrument;				// a MIDI track
	std::vector<Note> notes;
	std::vector<Unit> effects;
	double volume = 1;
	std::vector<std::pair<SInt64, double>> automation;	// of the volume: frame, value
};
struct Project
{
	std::string folder;
	std::vector<std::pair<double, double>> tempo = { { 0, 120 } };	// beat, BPM
	std::vector<Track> tracks;
	SInt64 length = 0;
	std::vector<std::string> missing;

	std::string media(const std::string& file) const { return folder + "/Media/" + file; }
	MusicSequence sequence() const;
	void save() const;
	static Project open(const std::string& folder);
};

MusicSequence Project::sequence() const
{
	MusicSequence s; MusicTrack t;
	NewMusicSequence(&s); MusicSequenceGetTempoTrack(s, &t);
	for (auto& p : tempo) MusicTrackNewExtendedTempoEvent(t, p.first, p.second);
	for (auto& track : tracks)
	{
		if (!track.instrument.type) continue;
		CHECK_EQ(MusicSequenceNewTrack(s, &t), noErr);
		for (auto& n : track.notes)
		{
			const MIDINoteMessage m = { 0, UInt8(n.key), UInt8(n.velocity), 0, Float32(n.length) };
			CHECK_EQ(MusicTrackNewMIDINoteEvent(t, n.beat, &m), noErr);
		}
	}
	return s;
}

static Dict saved(const Unit& u) { Dict d = dict(); put(d, "type", u.type); put(d, "subtype", u.subtype); put(d, "state", u.state); return d; }
static Unit loaded(CFDictionaryRef d)
{
	Unit u; u.type = number(d, "type"); u.subtype = number(d, "subtype");
	if (CFTypeRef s = CFDictionaryGetValue(d, CFSTR("state"))) u.state = Ref<CFPropertyListRef>(CFRetain(s));
	return u;
}

void Project::save() const
{
	Dict d = dict(); Array ts = array(), tempi = array();
	mkdir(folder.c_str(), 0755); mkdir((folder + "/Media").c_str(), 0755);
	put(d, "length", length);
	for (auto& p : tempo) { Dict e = dict(); put(e, "beat", p.first); put(e, "bpm", p.second); CFArrayAppendValue(tempi, e); }
	for (auto& t : tracks)
	{
		Dict e = dict(); Array regions = array(), effects = array(), points = array();
		put(e, "name", string(t.name)); put(e, "volume", t.volume);
		for (auto& r : t.regions)
		{
			Dict x = dict(); put(x, "file", string(r.file)); put(x, "start", r.start); put(x, "offset", r.offset); put(x, "length", r.length);
			put(x, "fadeIn", r.fadeIn); put(x, "fadeOut", r.fadeOut); put(x, "gain", r.gain); CFArrayAppendValue(regions, x);
		}
		for (auto& u : t.effects) CFArrayAppendValue(effects, saved(u));
		for (auto& p : t.automation) { Dict x = dict(); put(x, "frame", p.first); put(x, "value", p.second); CFArrayAppendValue(points, x); }
		put(e, "regions", regions); put(e, "effects", effects); put(e, "automation", points);
		if (t.instrument.type) put(e, "instrument", saved(t.instrument));
		CFArrayAppendValue(ts, e);
	}
	put(d, "tracks", ts); put(d, "tempo", tempi);
	MusicSequence s = sequence();
	CHECK_EQ(MusicSequenceFileCreate(s, url(folder + "/Notes.mid"), kMusicSequenceFile_MIDIType, kMusicSequenceFileFlags_EraseFile, 960), noErr);
	DisposeMusicSequence(s);
	/* written beside the old one and exchanged with it, so that a crash leaves one of them */
	CFErrorRef error = NULL;
	Ref<CFDataRef> data(CFPropertyListCreateData(NULL, d, kCFPropertyListXMLFormat_v1_0, 0, &error));
	CHECK(data.ref != NULL && !error);
	const std::string path = folder + "/Project.plist", temporary = path + ".new";
	FILE* f = fopen(temporary.c_str(), "wb");
	CHECK(f && fwrite(CFDataGetBytePtr(data), 1, CFDataGetLength(data), f) == size_t(CFDataGetLength(data)));
	CHECK(!fflush(f) && !fsync(fileno(f))); fclose(f);
	CHECK_EQ(rename(temporary.c_str(), path.c_str()), 0);
}

template <typename F> static void each(CFDictionaryRef d, const char* key, F f)
{
	CFArrayRef a = (CFArrayRef) CFDictionaryGetValue(d, string(key));
	for (CFIndex i = 0; a && i < CFArrayGetCount(a); i++) f((CFDictionaryRef) CFArrayGetValueAtIndex(a, i));
}

static std::string contents(const std::string& path)
{
	std::string s; char b[65536]; FILE* f = fopen(path.c_str(), "rb");
	CHECK(f != NULL, "%s", path.c_str());
	for (size_t n; f && (n = fread(b, 1, sizeof(b), f)) > 0;) s.append(b, n);
	if (f) fclose(f);
	return s;
}

Project Project::open(const std::string& folder)
{
	Project p; p.folder = folder; p.tempo.clear();
	const std::string bytes = contents(folder + "/Project.plist");
	Ref<CFDataRef> data(CFDataCreate(NULL, (const UInt8*) bytes.data(), bytes.size()));
	Ref<CFPropertyListRef> list(CFPropertyListCreateWithData(NULL, data, kCFPropertyListImmutable, NULL, NULL));
	CHECK(list.ref && CFGetTypeID(list) == CFDictionaryGetTypeID());
	CFDictionaryRef d = (CFDictionaryRef) list.ref;
	p.length = number(d, "length");
	each(d, "tempo", [&](CFDictionaryRef e) { p.tempo.push_back({ number(e, "beat"), number(e, "bpm") }); });
	each(d, "tracks", [&](CFDictionaryRef e) {
		Track t; t.name = text(e, "name"); t.volume = number(e, "volume");
		each(e, "regions", [&](CFDictionaryRef x) {
			Region r; r.file = text(x, "file"); r.start = number(x, "start"); r.offset = number(x, "offset"); r.length = number(x, "length");
			r.fadeIn = number(x, "fadeIn"); r.fadeOut = number(x, "fadeOut"); r.gain = number(x, "gain"); t.regions.push_back(r);
			if (access(p.media(r.file).c_str(), R_OK) != 0) p.missing.push_back(r.file);
		});
		each(e, "effects", [&](CFDictionaryRef x) { t.effects.push_back(loaded(x)); });
		each(e, "automation", [&](CFDictionaryRef x) { t.automation.push_back({ SInt64(number(x, "frame")), number(x, "value") }); });
		if (CFTypeRef i = CFDictionaryGetValue(e, CFSTR("instrument"))) t.instrument = loaded((CFDictionaryRef) i);
		p.tracks.push_back(t);
	});
	/* The notes come from the MIDI file */
	MusicSequence s; NewMusicSequence(&s);
	CHECK_EQ(MusicSequenceFileLoad(s, url(folder + "/Notes.mid"), kMusicSequenceFile_MIDIType, 0), noErr);
	UInt32 index = 0;
	for (auto& t : p.tracks)
	{
		if (!t.instrument.type) continue;
		MusicTrack track; MusicEventIterator it; Boolean has = false;
		CHECK_EQ(MusicSequenceGetIndTrack(s, index++, &track), noErr);
		NewMusicEventIterator(track, &it);
		for (MusicEventIteratorHasCurrentEvent(it, &has); has; MusicEventIteratorNextEvent(it), MusicEventIteratorHasCurrentEvent(it, &has))
		{
			MusicTimeStamp beat; MusicEventType type; const void* e; UInt32 size;
			MusicEventIteratorGetEventInfo(it, &beat, &type, &e, &size);
			if (type != kMusicEventType_MIDINoteMessage) continue;
			const MIDINoteMessage* m = (const MIDINoteMessage*) e;
			t.notes.push_back({ beat, m->duration, m->note, m->velocity });
		}
		DisposeMusicEventIterator(it);
	}
	DisposeMusicSequence(s);
	return p;
}

/* ----------------------------------------------------------------------------------- The engine */
struct Engine
{
	struct Clip { Region region; std::shared_ptr<Stereo> sound; };
	struct Event { SInt64 frame; UInt32 status, key, velocity; };
	struct Channel
	{
		Engine* engine; UInt32 bus = 0; SInt64 delay = 0;
		std::vector<Clip> clips;
		std::vector<Event> events; size_t next = 0;
		AudioUnit instrument = NULL;
		std::vector<std::pair<SInt64, double>> automation;
		std::vector<AudioUnit> units;
	};

	AUGraph graph = NULL;
	AudioUnit output = NULL, mixer = NULL;
	std::vector<std::unique_ptr<Channel>> channels;
	SInt64 latency = 0;			// of the longest path; every other one is delayed to match
	SInt64 position = 0;			// project frame of the slice being rendered
	std::atomic<UInt64> startedAt{0};	// host time of frame 0, when a device plays
	std::atomic<SInt64> played{0};
	std::atomic<int> problems{0};
	double seconds = 0;

	Engine(const Project& p, OSType outputType = kAudioUnitSubType_GenericOutput);
	~Engine() { AUGraphStop(graph); AUGraphUninitialize(graph); AUGraphClose(graph); DisposeAUGraph(graph); }

	AUNode add(OSType type, OSType subtype, AudioUnit* unit)
	{
		const AudioComponentDescription d = { type, subtype, kAudioUnitManufacturer_Apple, 0, 0 };
		AUNode n = 0;
		CHECK_EQ(AUGraphAddNode(graph, &d, &n), noErr); CHECK_EQ(AUGraphNodeInfo(graph, n, NULL, unit), noErr);
		const UInt32 most = 4096;
		AudioUnitSetProperty(*unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &most, sizeof(most));
		return n;
	}
	static void format(AudioUnit u, AudioUnitScope scope, UInt32 bus = 0) { CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, scope, bus, floatFormat(kRate, 2)), noErr); }

	/* Sums the regions of one track. Fades are linear and end at the edges of the region. */
	static OSStatus play(void* user, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* out)
	{
		const Channel& ch = *(Channel*) user;
		const SInt64 from = ch.engine->position - ch.delay;
		for (UInt32 c = 0; c < 2; c++)
		{
			Float32* to = (Float32*) out->mBuffers[c].mData;
			memset(to, 0, frames * sizeof(Float32));
			for (const Clip& clip : ch.clips)
			{
				const Region& r = clip.region; const Samples& s = (*clip.sound)[c];
				for (SInt64 i = std::max<SInt64>(0, r.start - from); i < std::min<SInt64>(frames, r.start + r.length - from); i++)
				{
					const SInt64 in = from + i - r.start, left = r.length - in;
					double g = r.gain;
					if (in < r.fadeIn) g *= double(in) / r.fadeIn;
					if (left < r.fadeOut) g *= double(left) / r.fadeOut;
					if (r.offset + in < SInt64(s.size())) to[i] += Float32(g * s[r.offset + in]);
				}
			}
		}
		return noErr;
	}

	static double at(const std::vector<std::pair<SInt64, double>>& points, SInt64 frame)
	{
		if (frame <= points.front().first) return points.front().second;
		for (size_t i = 1; i < points.size(); i++)
			if (frame < points[i].first)
				return points[i - 1].second + (points[i].second - points[i - 1].second) * (frame - points[i - 1].first) / (points[i].first - points[i - 1].first);
		return points.back().second;
	}

	/* Before each slice: the notes and the automation that fall into it */
	static OSStatus slice(void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* now, UInt32, UInt32 frames, AudioBufferList*)
	{
		Engine& e = *(Engine*) user;
		if (*flags & kAudioUnitRenderAction_PostRender)
		{
			if (*flags & kAudioUnitRenderAction_PostRenderError) e.problems++;
			e.position += frames; e.played = e.position;
			return noErr;
		}
		if (!(*flags & kAudioUnitRenderAction_PreRender)) return noErr;
		if (!e.position && now->mFlags & kAudioTimeStampHostTimeValid) e.startedAt = now->mHostTime;
		for (auto& ch : e.channels)
		{
			const SInt64 from = e.position - ch->delay;
			for (; ch->next < ch->events.size() && ch->events[ch->next].frame < from + frames; ch->next++)
			{
				const Event& v = ch->events[ch->next];
				if (MusicDeviceMIDIEvent(ch->instrument, v.status, v.key, v.velocity, std::max<SInt64>(0, v.frame - from)) != noErr) e.problems++;
			}
			if (ch->automation.empty()) continue;
			/* the automation is that of what is heard, which has been through all of the latency */
			const SInt64 heard = e.position - e.latency;
			for (SInt64 a = heard, b; a < heard + frames; a = b)
			{
				b = heard + frames;
				for (auto& point : ch->automation) if (point.first > a && point.first < b) b = point.first;
				AudioUnitParameterEvent v = {};
				v.scope = kAudioUnitScope_Input; v.element = ch->bus; v.parameter = kMultiChannelMixerParam_Volume; v.eventType = kParameterEvent_Ramped;
				v.eventValues.ramp.startBufferOffset = SInt32(a - heard); v.eventValues.ramp.durationInFrames = UInt32(b - a);
				v.eventValues.ramp.startValue = at(ch->automation, a); v.eventValues.ramp.endValue = at(ch->automation, b);
				if (AudioUnitScheduleParameters(e.mixer, &v, 1) != noErr) e.problems++;
			}
		}
		return noErr;
	}

	/* What frames [0, length) of the project sound like */
	std::unique_ptr<Buffers> bounce(SInt64 length, UInt32 size = 512)
	{
		std::unique_ptr<Buffers> out(new Buffers(2, UInt32(length + latency)));
		const UInt64 begin = AudioGetCurrentHostTime();
		CHECK_EQ(renderAll(output, *out, size), noErr);
		seconds = AudioConvertHostTimeToNanos(AudioGetCurrentHostTime() - begin) * 1e-9;
		CHECK_EQ(problems.load(), 0);
		for (int c = 0; c < 2; c++) (*out)[c].erase((*out)[c].begin(), (*out)[c].begin() + latency);
		return out;
	}
};

Engine::Engine(const Project& p, OSType outputType)
{
	NewAUGraph(&graph); AUGraphOpen(graph);
	const AUNode out = add(kAudioUnitType_Output, outputType, &output), mix = add(kAudioUnitType_Mixer, kAudioUnitSubType_MultiChannelMixer, &mixer);
	CHECK_EQ(setProperty(mixer, kAudioUnitProperty_ElementCount, kAudioUnitScope_Input, 0, UInt32(std::max<size_t>(1, p.tracks.size()))), noErr);
	format(output, kAudioUnitScope_Input); format(mixer, kAudioUnitScope_Output);
	if (outputType == kAudioUnitSubType_GenericOutput) format(output, kAudioUnitScope_Output);
	CHECK_EQ(AUGraphConnectNodeInput(graph, mix, 0, out, 0), noErr);

	MusicSequence sequence = p.sequence();
	auto frameOf = [&](double beat) { Float64 s = 0; MusicSequenceGetSecondsForBeats(sequence, beat, &s); return SInt64(llround(s * kRate)); };
	std::map<std::string, std::shared_ptr<Stereo>> sounds;
	for (const Track& t : p.tracks)
	{
		channels.emplace_back(new Channel);
		Channel& ch = *channels.back();
		ch.engine = this; ch.bus = channels.size() - 1; ch.automation = t.automation;
		format(mixer, kAudioUnitScope_Input, ch.bus);
		CHECK_EQ(setParameter(mixer, kMultiChannelMixerParam_Volume, t.volume, kAudioUnitScope_Input, ch.bus), noErr);
		AUNode last = 0;
		if (t.instrument.type)
		{
			last = add(t.instrument.type, t.instrument.subtype, &ch.instrument);
			format(ch.instrument, kAudioUnitScope_Output);
			if (t.instrument.state) CHECK_EQ(setProperty(ch.instrument, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, t.instrument.state.ref), noErr);
			ch.units.push_back(ch.instrument);
			for (auto& n : t.notes)
			{
				ch.events.push_back({ frameOf(n.beat), 0x90, UInt32(n.key), UInt32(n.velocity) });
				ch.events.push_back({ frameOf(n.beat + n.length), 0x80, UInt32(n.key), 0 });
			}
			std::stable_sort(ch.events.begin(), ch.events.end(), [](const Event& a, const Event& b) { return a.frame != b.frame ? a.frame < b.frame : a.status < b.status; });
		}
		for (auto& r : t.regions)
		{
			auto& s = sounds[r.file];
			if (!s) { s = std::make_shared<Stereo>(); readSound(p.media(r.file), *s); }
			ch.clips.push_back({ r, s });
		}
		for (auto& u : t.effects)
		{
			AudioUnit unit;
			const AUNode n = add(u.type, u.subtype, &unit);
			format(unit, kAudioUnitScope_Input); format(unit, kAudioUnitScope_Output);
			if (u.state) CHECK_EQ(setProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, u.state.ref), noErr);
			if (last) CHECK_EQ(AUGraphConnectNodeInput(graph, last, 0, n, 0), noErr);
			else { const AURenderCallbackStruct cb = { play, &ch }; CHECK_EQ(AUGraphSetNodeInputCallback(graph, n, 0, &cb), noErr); }
			last = n; ch.units.push_back(unit);
		}
		if (last) CHECK_EQ(AUGraphConnectNodeInput(graph, last, 0, mix, ch.bus), noErr);
		else { const AURenderCallbackStruct cb = { play, &ch }; CHECK_EQ(AUGraphSetNodeInputCallback(graph, mix, ch.bus, &cb), noErr); }
	}
	DisposeMusicSequence(sequence);
	CHECK_EQ(AUGraphAddRenderNotify(graph, slice, this), noErr);
	CHECK_EQ(AUGraphInitialize(graph), noErr);
	std::vector<SInt64> own;
	for (auto& ch : channels)
	{
		double sum = 0;
		for (AudioUnit u : ch->units) sum += property<Float64>(u, kAudioUnitProperty_Latency, kAudioUnitScope_Global);
		own.push_back(llround(sum * kRate)); latency = std::max(latency, own.back());
	}
	for (size_t i = 0; i < own.size(); i++) channels[i]->delay = latency - own[i];
}

/* ----------------------------------------------------------------------------- What is compared */
static double furthest(const Samples& a, const std::function<double(SInt64)>& expected, SInt64* where)
{
	double worst = 0;
	for (size_t i = 0; i < a.size(); i++) { const double d = fabs(a[i] - expected(i)); if (!(d <= worst)) { worst = d; *where = i; } }
	return worst;
}
#define SOUNDS_LIKE(samples, expected, tolerance) do { SInt64 at_ = -1; const double d_ = furthest(samples, expected, &at_); CHECK(d_ <= (tolerance), "off by %g at %lld", d_, at_); } while (0)
static bool same(Buffers& a, Buffers& b) { return a[0] == b[0] && a[1] == b[1]; }

static double sine(double hz, SInt64 i) { return 0.25 * sin(2 * M_PI * hz * i / kRate); }
static std::string root;

static Project audioProject(const std::string& name)
{
	Project p; p.folder = root + "/" + name; p.length = 96000;
	mkdir(p.folder.c_str(), 0755); mkdir((p.folder + "/Media").c_str(), 0755);
	Stereo a, b;
	for (SInt64 i = 0; i < 48000; i++) { a[0].push_back(sine(440, i)); a[1].push_back(sine(660, i)); b[0].push_back(sine(100, i)); b[1].push_back(-sine(100, i)); }
	writeSound(p.media("a.wav"), kAudioFileWAVEType, 32, a); writeSound(p.media("b.aif"), kAudioFileAIFFType, 24, b);
	Track one, two;
	one.name = "Gitarre – é 日本"; one.volume = 0.5;
	one.regions.push_back({ "a.wav", 1000, 0, 48000, 480, 4800, 1 });
	two.name = "Bass"; two.regions.push_back({ "b.aif", 24001, 12000, 30000, 0, 0, 0.8 });
	p.tracks = { one, two };
	return p;
}
static double audioExpected(int c, SInt64 i)
{
	double v = 0;
	SInt64 in = i - 1000;
	if (in >= 0 && in < 48000) v += 0.5 * sine(c ? 660 : 440, in) * (in < 480 ? in / 480.0 : 1) * (48000 - in < 4800 ? (48000 - in) / 4800.0 : 1);
	in = i - 24001;
	if (in >= 0 && in < 30000) v += 0.8 * (c ? -1 : 1) * sine(100, in + 12000);
	return v;
}

static Unit unit(OSType type, OSType subtype, const std::function<void(AudioUnit)>& set)
{
	Unit u; u.type = type; u.subtype = subtype;
	AudioUnit a = makeApple(type, subtype);
	set(a);
	u.state = Ref<CFPropertyListRef>(property<CFPropertyListRef>(a, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global));
	AudioComponentInstanceDispose(a);
	return u;
}

/* One of everything */
static Project fullProject(const std::string& name)
{
	Project p = audioProject(name);
	p.tempo = { { 0, 120 }, { 2, 90 } };
	p.tracks[0].automation = { { 0, 0 }, { 24000, 1 }, { 60000, 0.25 } };
	p.tracks[0].effects.push_back(unit(kAudioUnitType_Effect, kAudioUnitSubType_NBandEQ, [](AudioUnit u) {
		setParameter(u, kAUNBandEQParam_BypassBand, 0); setParameter(u, kAUNBandEQParam_Frequency, 440); setParameter(u, kAUNBandEQParam_Gain, 6); }));
	p.tracks[1].effects.push_back(unit(kAudioUnitType_Effect, kAudioUnitSubType_PeakLimiter, [](AudioUnit u) { setParameter(u, kLimiterParam_PreGain, 3); }));
	Track keys; keys.name = "Sampler"; keys.volume = 0.7;
	keys.instrument = unit(kAudioUnitType_MusicDevice, kAudioUnitSubType_Sampler, [&](AudioUnit u) {
		Array files = array(); CFArrayAppendValue(files, url(p.media("a.wav")));
		CFArrayRef list = files;
		CHECK_EQ(setProperty(u, kAUSamplerProperty_LoadAudioFiles, kAudioUnitScope_Global, 0, list), noErr); });
	for (int i = 0; i < 8; i++) keys.notes.push_back({ i * 0.5, 0.25, 60 + i, 100 - i * 5 });
	keys.effects.push_back(unit(kAudioUnitType_Effect, kAudioUnitSubType_Delay, [](AudioUnit u) { setParameter(u, kDelayParam_DelayTime, 0.1); }));
	p.tracks.push_back(keys);
	return p;
}

/* ------------------------------------------------------------------------------------ Workflows */
static void mixing_regions(void)
{
	Engine e(audioProject("mix"));
	auto out = e.bounce(96000);
	for (int c = 0; c < 2; c++) SOUNDS_LIKE((*out)[c], [&](SInt64 i) { return audioExpected(c, i); }, 1e-6);
}

static void volume_automation(void)
{
	Project p = audioProject("automation");
	p.tracks.erase(p.tracks.begin());
	p.tracks[0].regions[0] = { "b.aif", 0, 0, 48000, 0, 0, 1 };
	p.tracks[0].automation = { { 1000, 0 }, { 11111, 1 }, { 11112, 0.2 }, { 40000, 0.9 } };
	for (UInt32 size : { 512, 333 })
	{
		Engine e(p);
		auto out = e.bounce(48000, size);
		SOUNDS_LIKE((*out)[0], [&](SInt64 i) { return sine(100, i) * Engine::at(p.tracks[0].automation, i); }, 2e-4);
	}
}

/* A click on every track, one of them through a limiter that looks ahead */
static void latency_compensation(void)
{
	Project p = audioProject("latency"); Stereo click;
	for (int c = 0; c < 2; c++) { click[c].assign(100, 0); click[c][0] = 0.5; }
	writeSound(p.media("click.wav"), kAudioFileWAVEType, 32, click);
	p.tracks[0] = p.tracks[1] = Track();
	for (auto& t : p.tracks) t.regions.push_back({ "click.wav", 5000, 0, 100, 0, 0, 1 });
	Engine dry(p);
	CHECK_EQ(dry.latency, 0);
	p.tracks[1].effects.push_back(unit(kAudioUnitType_Effect, kAudioUnitSubType_PeakLimiter, [](AudioUnit) {}));
	Engine wet(p);
	CHECK(wet.latency > 0);
	auto a = dry.bounce(10000), b = wet.bounce(10000);
	for (auto* out : { a.get(), b.get() })
	{
		const Samples& s = (*out)[0];
		CHECK_EQ(std::max_element(s.begin(), s.end()) - s.begin(), 5000); CHECK_NEAR(s[5000], 1, 0.02); CHECK_NEAR(s[4999], 0, 1e-3); CHECK_NEAR(s[5001], 0, 1e-3);
	}
}

/* Notes follow the tempo: at 120 BPM a beat takes 24,000 frames, from beat 2 on at 90 BPM 32,000 */
static void midi_track(void)
{
	Project p = fullProject("midi");
	p.tracks.erase(p.tracks.begin(), p.tracks.begin() + 2); p.tracks[0].effects.clear(); p.tracks[0].volume = 1;
	p.tracks[0].notes = { { 0, 0.05, 60, 127 }, { 1, 0.05, 60, 127 }, { 3, 0.05, 60, 127 } };
	Engine e(p); CHECK_EQ(e.channels[0]->events[4].frame, 80000);
	auto out = e.bounce(96000);
	const Samples& s = (*out)[0];
	for (SInt64 start : { 0, 24000, 80000 })
	{
		CHECK(rms(s, start, start + 1000) > 0.02, "%lld: %g", start, rms(s, start, start + 1000));
		if (start) { CHECK(rms(s, start - 1000, start) < 1e-4, "%lld", start); CHECK_NEAR(s[start], s[0], 1e-6); CHECK_NEAR(s[start + 50], s[50], 1e-5); }
	}
}

static void bounce_does_not_depend_on_the_slices(void)
{
	const Project p = fullProject("slices");
	auto reference = Engine(p).bounce(p.length, 512);
	CHECK(rms((*reference)[0]) > 0.01);
	for (UInt32 size : { 64, 1023, 4096 })
	{
		auto out = Engine(p).bounce(p.length, size); SInt64 at = 0;
		for (int c = 0; c < 2; c++) { const double d = furthest((*out)[c], [&](SInt64 i) { return (*reference)[c][i]; }, &at); CHECK(d < 1e-3, "%u frames: off by %g at %lld", size, d, at); }
	}
}

static void save_and_open(void)
{
	Project p = fullProject("saved");
	auto before = Engine(p).bounce(p.length);
	p.save();
	const std::string first = contents(p.folder + "/Project.plist"), notes = contents(p.folder + "/Notes.mid");
	for (int i = 0; i < 20; i++)
	{
		Project q = Project::open(p.folder);
		CHECK_EQ(q.tracks.size(), 3); CHECK(q.tracks[0].name == p.tracks[0].name); CHECK(q.missing.empty()); CHECK_EQ(q.tracks[2].notes.size(), 8);
		q.save();
		CHECK(contents(p.folder + "/Project.plist") == first, "round %d", i); CHECK(contents(p.folder + "/Notes.mid") == notes, "round %d", i);
		if (i % 5 == 0) { auto after = Engine(q).bounce(q.length); CHECK(same(*before, *after), "round %d", i); }
	}
	/* Moved as a whole; an instrument finds its files again, or the project says what is gone */
	const std::string elsewhere = p.folder + " (Kopie)";
	CHECK_EQ(rename(p.folder.c_str(), elsewhere.c_str()), 0);
	Project q = Project::open(elsewhere);
	CHECK(q.missing.empty());
	q.tracks.pop_back(); q.tracks[1].effects.clear(); q.tracks[0].effects.clear(); q.tracks[0].automation.clear();
	auto moved = Engine(q).bounce(q.length);
	SOUNDS_LIKE((*moved)[0], [&](SInt64 i) { return audioExpected(0, i); }, 1e-6);
	unlink(q.media("a.wav").c_str());
	q.save(); q = Project::open(elsewhere);
	CHECK_EQ(q.missing.size(), 1); CHECK(q.missing[0] == "a.wav");
	auto silent = Engine(q).bounce(q.length);
	SOUNDS_LIKE((*silent)[0], [&](SInt64 i) { return i >= 24001 && i < 54001 ? 0.8 * sine(100, i - 12001) : 0; }, 1e-6);
}

/* Cutting a region and joining, crossfading, comping and repeating its parts */
static void editing_regions(void)
{
	Project p = audioProject("edit"); p.tracks.resize(1); p.tracks[0].volume = 1;
	auto& r = p.tracks[0].regions;
	auto render = [&] { return Engine(p).bounce(96000, 500); };
	r = { { "a.wav", 0, 0, 48000, 0, 0, 1 } };
	auto whole = render();
	r = { { "a.wav", 0, 0, 12345, 0, 0, 1 }, { "a.wav", 12345, 12345, 1, 0, 0, 1 }, { "a.wav", 12346, 12346, 48000 - 12346, 0, 0, 1 } };
	CHECK(same(*whole, *render()), "cut and joined");
	r = { { "a.wav", 0, 0, 20480, 0, 480, 1 }, { "a.wav", 20000, 20000, 28000, 480, 0, 1 } };	/* the fades of the same material add up to it */
	auto faded = render();
	for (int c = 0; c < 2; c++) SOUNDS_LIKE((*faded)[c], [&](SInt64 i) { return (*whole)[c][i]; }, 1e-6);
	r.clear(); for (int i = 0; i < 8; i++) r.push_back({ "a.wav", i * 12000, 0, 12000, 0, 0, 1 });	/* a loop of 110 periods */
	auto loop = render();
	SOUNDS_LIKE((*loop)[0], [&](SInt64 i) { return sine(440, i % 12000); }, 1e-6);
	CHECK_NEAR(tone((*loop)[0], 440, kRate), 0.25, 1e-3);
}

/* A loop recorded at 100 BPM in a project at 125 BPM: four fifths as long, at the same pitch */
static void loop_follows_the_tempo(void)
{
	AudioUnit u = makeApple(kAudioUnitType_FormatConverter, kAudioUnitSubType_NewTimePitch);
	Source source; source.sample = [](UInt32, Float64 t) { return t < 96000 ? Float32(sine(440, SInt64(t)) * (fmod(t, 28800) < 14400)) : 0; };
	for (AudioUnitScope s : { kAudioUnitScope_Input, kAudioUnitScope_Output }) CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, s, 0, floatFormat(kRate, 2)), noErr);
	CHECK_EQ(setProperty(u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, source.callback()), noErr);
	CHECK_EQ(setParameter(u, kNewTimePitchParam_Rate, 1.25), noErr); CHECK_EQ(AudioUnitInitialize(u), noErr);
	const SInt64 latency = llround(property<Float64>(u, kAudioUnitProperty_Latency, kAudioUnitScope_Global) * kRate);
	Buffers out(2, 76800); CHECK_EQ(renderAll(u, out, 512), noErr);
	const Samples& s = out[0];
	for (int beat = 0; beat < 3; beat++)	/* the bursts start every 23,040 frames now */
	{
		const SInt64 start = beat * 23040 + latency;
		CHECK(rms(s, start + 2000, start + 9500) > 0.12, "%d: %g", beat, rms(s, start + 2000, start + 9500)); CHECK(rms(s, start + 13500, start + 21000) < 0.03, "%d: %g", beat, rms(s, start + 13500, start + 21000));
		CHECK_NEAR(tone(s, 440, kRate, start + 2000, start + 9500), 0.25, 0.05); CHECK(tone(s, 550, kRate, start + 2000, start + 9500) < 0.03);
	}
	AudioUnitUninitialize(u); AudioComponentInstanceDispose(u);
}

/* ------------------------------------------------------------------- Playing and recording live */
static AudioObjectID device(const char* uid)
{
	const AudioObjectPropertyAddress a = { kAudioHardwarePropertyDeviceForUID, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMaster };
	Ref<CFStringRef> s = string(uid); CFStringRef name = s; AudioObjectID id = 0;
	AudioValueTranslation t = { &name, sizeof(name), &id, sizeof(id) }; UInt32 size = sizeof(t);
	AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &size, &t);
	return id;
}
struct Recorder
{
	AudioUnit unit; Buffers slice{2, 4096}; Stereo take; std::atomic<size_t> frames{0}; UInt64 first = 0; std::atomic<int> problems{0};
	static OSStatus input(void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* ts, UInt32, UInt32 n, AudioBufferList*)
	{
		Recorder& r = *(Recorder*) user; const size_t at = r.frames;
		if (AudioUnitRender(r.unit, flags, ts, 1, n, r.slice.list(0, n)) != noErr) { r.problems++; return noErr; }
		if (!at) r.first = ts->mHostTime;
		if (at + n > r.take[0].size()) return noErr;
		for (int c = 0; c < 2; c++) std::copy_n(r.slice[c].begin(), n, r.take[c].begin() + at);
		r.frames = at + n;
		return noErr;
	}
	Recorder(size_t most)
	{
		take[0].resize(most); take[1].resize(most);
		unit = makeApple(kAudioUnitType_Output, kAudioUnitSubType_HALOutput);
		CHECK_EQ(setProperty(unit, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, UInt32(1)), noErr); CHECK_EQ(setProperty(unit, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0, UInt32(0)), noErr);
		CHECK_EQ(setProperty(unit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, device("PulseAudio:Source:loopin")), noErr);
		CHECK_EQ(setProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1, floatFormat(kRate, 2)), noErr);
		CHECK_EQ(setProperty(unit, kAudioOutputUnitProperty_SetInputCallback, kAudioUnitScope_Global, 1, AURenderCallbackStruct{ input, this }), noErr);
		CHECK_EQ(AudioUnitInitialize(unit), noErr); CHECK_EQ(AudioOutputUnitStart(unit), noErr);
	}
	void stop() { AudioOutputUnitStop(unit); AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit); }
};

/* Plays the project while the input records what the device plays, puts the take on a new track
 * where the clocks say it belongs, and saves, opens and bounces the result. */
static void record_against_playback(void)
{
	Project p = fullProject("record");
	auto expected = Engine(p).bounce(p.length);
	Engine live(p, kAudioUnitSubType_DefaultOutput);
	Recorder r(6 * 48000);
	for (int i = 0; i < 500 && r.frames < 4800; i++) usleep(10000);
	CHECK_EQ(AUGraphStart(live.graph), noErr);
	for (int i = 0; i < 1000 && live.played < p.length + live.latency + 9600; i++) usleep(10000);
	AUGraphStop(live.graph); r.stop();
	CHECK(live.played >= p.length); CHECK_EQ(live.problems.load(), 0); CHECK_EQ(r.problems.load(), 0);

	/* Project frame 0 was heard at startedAt + latency */
	const SInt64 offset = llround((double(AudioConvertHostTimeToNanos(live.startedAt)) - double(AudioConvertHostTimeToNanos(r.first))) * 1e-9 * kRate) + live.latency;
	CHECK(offset > 0 && offset + p.length < SInt64(r.frames), "%lld of %zu", offset, r.frames.load());
	Stereo take; for (int c = 0; c < 2; c++) take[c].assign(r.take[c].begin(), r.take[c].begin() + r.frames);
	Track t; t.name = "Take 1"; t.regions.push_back({ "take 1.wav", 0, offset, p.length, 0, 0, 1 });
	Project q = p; q.tracks = { t }; writeSound(q.media("take 1.wav"), kAudioFileWAVEType, 24, take); q.save();
	auto again = Engine(Project::open(q.folder)).bounce(p.length);
	double best = 1e9, power = rms((*expected)[0]); int lag = 0;
	for (int d = -200; d <= 200; d++)
	{
		double sum = 0; for (SInt64 i = 1000; i < p.length - 1000; i += 7) { const double x = (*again)[0][i] - (*expected)[0][i - d]; sum += x * x; }
		if (sum < best) { best = sum; lag = d; }
	}
	double worst = 0; for (SInt64 i = 1000; i < p.length - 1000; i++) worst = std::max(worst, fabs(double((*again)[0][i]) - (*expected)[0][i - lag]));
	printf("  the take lies %d frames from where it was played, and differs by up to %g (level %g)\n", lag, worst, power);
	CHECK(abs(lag) < 200); CHECK(worst < 1e-3, "%g", worst);
}

static void repeated_transport(void)
{
	Project p = fullProject("transport"); Engine live(p, kAudioUnitSubType_DefaultOutput);
	for (int i = 0; i < 20; i++)
	{
		const SInt64 before = live.played;
		CHECK_EQ(AUGraphStart(live.graph), noErr);
		for (int k = 0; k < 500 && live.played <= before; k++) usleep(1000);
		CHECK(live.played > before, "start %d", i);
		CHECK_EQ(AUGraphStop(live.graph), noErr); Boolean running = true; AUGraphIsRunning(live.graph, &running); CHECK(!running);
		const SInt64 stopped = live.played; usleep(5000); CHECK_EQ(live.played.load(), stopped);
	}
	CHECK_EQ(live.problems.load(), 0);
}

/* ------------------------------------------------------------------------------------ Endurance */
static void many_tracks(void)
{
	Project p = fullProject("many"); std::vector<Track> set = p.tracks;
	p.tracks.clear(); for (int i = 0; i < 32; i++) for (auto& t : set) p.tracks.push_back(t);
	p.length = 48000 * 5;
	Engine e(p); auto out = e.bounce(p.length);
	printf("  %zu tracks: %.1f times faster than real time\n", p.tracks.size(), 5 / e.seconds);
	CHECK(e.seconds < 5); CHECK(rms((*out)[0]) > 0.1);
}

/* Half an hour: positions stay exact and memory does not grow */
static void long_project(void)
{
	Project p = audioProject("long"); const SInt64 end = SInt64(48000) * 1800;
	p.tracks[0].volume = 1; p.tracks[0].regions = { { "a.wav", end - 48000, 0, 48000, 0, 0, 1 } }; p.tracks[1].regions = { { "b.aif", 0, 0, 48000, 0, 0, 1 } };
	p.tracks[1].effects.push_back(unit(kAudioUnitType_Effect, kAudioUnitSubType_NBandEQ, [](AudioUnit) {}));
	Engine e(p); Buffers b(2, 4096); rusage first = {}, last = {};
	SInt64 wrong = 0;
	for (SInt64 at = 0; at < end; at += 4096)
	{
		AudioTimeStamp ts = {}; ts.mFlags = kAudioTimeStampSampleTimeValid; ts.mSampleTime = at; AudioUnitRenderActionFlags flags = 0;
		if (AudioUnitRender(e.output, &flags, &ts, 0, 4096, b.list()) != noErr) wrong++;
		for (SInt64 i = 0; i < 4096 && at + i < end; i++)
		{
			const SInt64 k = at + i;
			if (k < 60000) continue;
			if (fabs(b[0][i] - (k >= end - 48000 ? sine(440, k - end + 48000) : 0)) > 1e-6) wrong++;
		}
		if (at == 4096 * 100) getrusage(RUSAGE_SELF, &first);
	}
	getrusage(RUSAGE_SELF, &last);
	CHECK_EQ(wrong, 0); CHECK_EQ(e.problems.load(), 0);
	CHECK(last.ru_maxrss - first.ru_maxrss < 4 << 20, "%ld", last.ru_maxrss - first.ru_maxrss);
}

static void bounce_to_files(void)
{
	const Project p = fullProject("bounce"); auto out = Engine(p).bounce(p.length); Stereo s, back;
	for (int c = 0; c < 2; c++) s[c] = (*out)[c];
	for (auto& f : { std::make_pair("mix.wav", kAudioFileWAVEType), std::make_pair("mix.aif", kAudioFileAIFFType), std::make_pair("mix.caf", kAudioFileCAFType) })
		for (int bits : { 16, 24, 32 })
		{
			if (bits == 32 && f.second == kAudioFileAIFFType) continue;	/* AIFF has no floating point; AIFC does */
			const std::string path = p.folder + "/" + f.first;
			writeSound(path, f.second, bits, s); CHECK(readSound(path, back)); CHECK_EQ(back[0].size(), s[0].size());
			for (int c = 0; c < 2; c++) SOUNDS_LIKE(back[c], [&](SInt64 i) { return s[c][i]; }, bits == 32 ? 0 : 1.01 / (1 << (bits - 1)));
		}
}

int main(void)
{
	char name[] = "/tmp/daw.XXXXXX"; root = mkdtemp(name);
	CASE(mixing_regions); CASE(volume_automation); CASE(latency_compensation); CASE(midi_track); CASE(bounce_does_not_depend_on_the_slices);
	CASE(save_and_open); CASE(editing_regions); CASE(loop_follows_the_tempo); CASE(record_against_playback); CASE(repeated_transport);
	CASE(many_tracks); CASE(long_project); CASE(bounce_to_files);
	system(("rm -rf " + root).c_str());
	return CHECK_DONE();
}
