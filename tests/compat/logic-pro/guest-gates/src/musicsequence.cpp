/* LINK: AudioToolbox CoreFoundation CoreMIDI CoreAudio cxx */
/* MusicPlayer.h: tracks, iterators, tempo, Standard MIDI Files, playing to units and endpoints.
 * The files are written out by hand from the Standard MIDI Files 1.0 specification. */
#include "auhelpers.h"
#include "aufixtures.h"
#include <CoreAudio/HostTime.h>
#include <atomic>
#include <cmath>
#include <string>
#include <unistd.h>
#include <vector>

static MusicSequence make(void)
{
	MusicSequence s = NULL;
	CHECK_EQ(NewMusicSequence(&s), noErr);
	return s;
}
static MusicTrack newTrack(MusicSequence s)
{
	MusicTrack t = NULL;
	CHECK_EQ(MusicSequenceNewTrack(s, &t), noErr);
	return t;
}
static MusicTrack trackAt(MusicSequence s, UInt32 i)
{
	MusicTrack t = NULL;
	CHECK_EQ(MusicSequenceGetIndTrack(s, i, &t), noErr);
	return t;
}
static MusicTrack tempoOf(MusicSequence s)
{
	MusicTrack t = NULL;
	CHECK_EQ(MusicSequenceGetTempoTrack(s, &t), noErr);
	return t;
}
static UInt32 trackCount(MusicSequence s)
{
	UInt32 n = ~0;
	CHECK_EQ(MusicSequenceGetTrackCount(s, &n), noErr);
	return n;
}
static OSStatus note(MusicTrack t, MusicTimeStamp at, UInt8 key, Float32 duration = 0.5, UInt8 channel = 0, UInt8 velocity = 64)
{
	const MIDINoteMessage m = { channel, key, velocity, 0, duration };
	return MusicTrackNewMIDINoteEvent(t, at, &m);
}
static Float64 length(MusicTrack t)
{
	Float64 v = -1;
	UInt32 size = sizeof(v);
	CHECK_EQ(MusicTrackGetProperty(t, kSequenceTrackProperty_TrackLength, &v, &size), noErr);
	return v;
}

/* "time:type:first bytes" of all events; walks the iterator both ways */
static std::string dump(MusicTrack t)
{
	MusicEventIterator it;
	CHECK_EQ(NewMusicEventIterator(t, &it), noErr);
	std::string rv;
	int forward = 0, backward = 0;
	Boolean has;
	for (; MusicEventIteratorHasCurrentEvent(it, &has) == noErr && has; MusicEventIteratorNextEvent(it), forward++)
	{
		MusicTimeStamp time;
		MusicEventType type;
		const void* data;
		UInt32 size;
		CHECK_EQ(MusicEventIteratorGetEventInfo(it, &time, &type, &data, &size), noErr);
		char text[128];
		if (type == kMusicEventType_MIDINoteMessage)
		{
			const MIDINoteMessage* m = (const MIDINoteMessage*) data;
			snprintf(text, sizeof(text), "%g:n%d/%d/%d/%g ", time, m->channel, m->note, m->velocity, m->duration);
		}
		else if (type == kMusicEventType_MIDIChannelMessage)
		{
			const MIDIChannelMessage* m = (const MIDIChannelMessage*) data;
			snprintf(text, sizeof(text), "%g:c%02x/%d/%d ", time, m->status, m->data1, m->data2);
		}
		else if (type == kMusicEventType_ExtendedTempo)
			snprintf(text, sizeof(text), "%g:t%g ", time, round(((const ExtendedTempoEvent*) data)->bpm * 100) / 100);
		else if (type == kMusicEventType_Meta)
			snprintf(text, sizeof(text), "%g:m%02x/%u ", time, ((const MIDIMetaEvent*) data)->metaEventType, unsigned(((const MIDIMetaEvent*) data)->dataLength));
		else if (type == kMusicEventType_MIDIRawData)
			snprintf(text, sizeof(text), "%g:r%u ", time, unsigned(((const MIDIRawData*) data)->length));
		else
			snprintf(text, sizeof(text), "%g:%u ", time, unsigned(type));
		rv += text;
	}
	CHECK_EQ(MusicEventIteratorNextEvent(it), kAudioToolboxErr_EndOfTrack);
	while (MusicEventIteratorHasPreviousEvent(it, &has) == noErr && has)
	{
		MusicEventIteratorPreviousEvent(it);
		backward++;
	}
	CHECK_EQ(MusicEventIteratorPreviousEvent(it), kAudioToolboxErr_StartOfTrack);
	CHECK_EQ(forward, backward);
	CHECK_EQ(DisposeMusicEventIterator(it), noErr);
	if (!rv.empty())
		rv.pop_back();
	return rv;
}
#define CHECK_TRACK(track, want) do { const std::string got_ = dump(track); CHECK(got_ == (want), "%s", got_.c_str()); } while (0)

static void tracks(void)
{
	CHECK_EQ(NewMusicSequence(NULL), kAudio_ParamError);
	MusicSequence s = make(), other = make();
	MusicTrack a = newTrack(s), b = newTrack(s), foreign = newTrack(other);
	CHECK_EQ(trackCount(s), 2);
	CHECK(trackAt(s, 0) == a && trackAt(s, 1) == b);
	MusicTrack t = NULL;
	UInt32 i = 9;
	CHECK_EQ(MusicSequenceGetIndTrack(s, 2, &t), kAudioToolboxErr_TrackIndexError);
	CHECK_EQ(MusicSequenceGetTrackIndex(s, b, &i), noErr);
	CHECK_EQ(i, 1);
	CHECK_EQ(MusicSequenceGetTrackIndex(s, foreign, &i), kAudioToolboxErr_TrackNotFound);
	CHECK_EQ(MusicSequenceDisposeTrack(s, foreign), kAudioToolboxErr_TrackNotFound);
	CHECK_EQ(MusicSequenceDisposeTrack(s, tempoOf(s)), kAudioToolboxErr_TrackNotFound);
	MusicSequence back = NULL;
	CHECK_EQ(MusicTrackGetSequence(b, &back), noErr);
	CHECK(back == s);

	/* in the order of time, and of insertion */
	CHECK_EQ(note(a, 2, 62), noErr);
	CHECK_EQ(note(a, 0, 60, 1), noErr);
	CHECK_EQ(note(a, 1, 61), noErr);
	CHECK_EQ(note(a, 1, 72, 3), noErr);
	CHECK_TRACK(a, "0:n0/60/64/1 1:n0/61/64/0.5 1:n0/72/64/3 2:n0/62/64/0.5");
	CHECK_NEAR(length(a), 4, 0);

	/* what is not valid */
	CHECK(note(a, -1, 60) != noErr);
	CHECK(note(a, 0, 128) != noErr);
	CHECK(note(a, 0, 60, -1) != noErr);
	CHECK(note(a, 0, 60, 1, 16) != noErr);
	CHECK(note(NULL, 0, 60) != noErr);
	const MIDIChannelMessage bad = { 0xf0, 1, 2, 0 };
	CHECK(MusicTrackNewMIDIChannelEvent(a, 0, &bad) != noErr);
	CHECK(MusicTrackNewExtendedTempoEvent(tempoOf(s), 0, 0) != noErr);
	CHECK_EQ(MusicTrackNewExtendedTempoEvent(a, 0, 100), kAudioToolboxErr_InvalidEventType);
	CHECK_EQ(note(tempoOf(s), 0, 60), kAudioToolboxErr_InvalidEventType);

	/* a user event of any size */
	std::vector<UInt8> storage(5000, 7);
	MusicEventUserData* user = (MusicEventUserData*) storage.data();
	user->length = 4900;
	CHECK_EQ(MusicTrackNewUserEvent(b, 3, user), noErr);
	MusicEventIterator it;
	CHECK_EQ(NewMusicEventIterator(b, &it), noErr);
	const void* data = NULL;
	UInt32 size = 0;
	MusicEventType type = 0;
	CHECK_EQ(MusicEventIteratorGetEventInfo(it, NULL, &type, &data, &size), noErr);
	CHECK_EQ(type, kMusicEventType_User);
	CHECK(size == 4904 && data != user && !memcmp(data, user, size));
	/* the iterator outlives the track */
	CHECK_EQ(MusicSequenceDisposeTrack(s, b), noErr);
	CHECK(MusicEventIteratorGetEventInfo(it, NULL, &type, &data, &size) != noErr);
	CHECK_EQ(DisposeMusicEventIterator(it), noErr);
	CHECK_EQ(trackCount(s), 1);

	/* presets are kept */
	CFMutableDictionaryRef preset = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const AUPresetEvent event = { kAudioUnitScope_Global, 0, preset };
	const CFIndex before = CFGetRetainCount(preset);
	CHECK_EQ(MusicTrackNewAUPresetEvent(foreign, 0, &event), noErr);
	CHECK_EQ(MusicTrackCopyInsert(foreign, 0, 1, a, 9), noErr);
	CHECK_EQ(CFGetRetainCount(preset), before + 2);
	CHECK_EQ(DisposeMusicSequence(other), noErr);
	CHECK_EQ(CFGetRetainCount(preset), before + 1);
	CHECK_EQ(DisposeMusicSequence(s), noErr);
	CHECK_EQ(CFGetRetainCount(preset), before);
	CFRelease(preset);
	CHECK_EQ(DisposeMusicSequence(NULL), kAudio_ParamError);
}

static void properties(void)
{
	MusicSequence s = make();
	MusicTrack t = newTrack(s);
	UInt32 size = 0;
	CHECK_EQ(MusicTrackGetProperty(t, kSequenceTrackProperty_LoopInfo, NULL, &size), noErr);
	CHECK_EQ(size, sizeof(MusicTrackLoopInfo));
	MusicTrackLoopInfo loop = {};
	CHECK_EQ(MusicTrackGetProperty(t, kSequenceTrackProperty_LoopInfo, &loop, &size), noErr);
	CHECK(loop.loopDuration == 0 && loop.numberOfLoops == 1);
	loop = { 4, 3 };
	CHECK_EQ(MusicTrackSetProperty(t, kSequenceTrackProperty_LoopInfo, &loop, sizeof(loop)), noErr);
	CHECK(MusicTrackSetProperty(t, kSequenceTrackProperty_LoopInfo, &loop, 4) != noErr);
	loop = { -1, 1 };
	CHECK(MusicTrackSetProperty(t, kSequenceTrackProperty_LoopInfo, &loop, sizeof(loop)) != noErr);
	size = sizeof(loop);
	CHECK_EQ(MusicTrackGetProperty(t, kSequenceTrackProperty_LoopInfo, &loop, &size), noErr);
	CHECK(loop.loopDuration == 4 && loop.numberOfLoops == 3);
	size = 2;
	CHECK(MusicTrackGetProperty(t, kSequenceTrackProperty_LoopInfo, &loop, &size) != noErr);

	Boolean on = true, got = false;
	for (UInt32 id : { kSequenceTrackProperty_MuteStatus, kSequenceTrackProperty_SoloStatus })
	{
		CHECK_EQ(MusicTrackSetProperty(t, id, &on, sizeof(on)), noErr);
		size = sizeof(got);
		got = false;
		CHECK_EQ(MusicTrackGetProperty(t, id, &got, &size), noErr);
		CHECK(got);
	}
	MusicTimeStamp time = -2.5, read = 0;
	CHECK_EQ(MusicTrackSetProperty(t, kSequenceTrackProperty_OffsetTime, &time, sizeof(time)), noErr);
	size = sizeof(read);
	CHECK_EQ(MusicTrackGetProperty(t, kSequenceTrackProperty_OffsetTime, &read, &size), noErr);
	CHECK_NEAR(read, -2.5, 0);
	CHECK(MusicTrackSetProperty(t, kSequenceTrackProperty_TrackLength, &time, sizeof(time)) != noErr);
	time = 16;
	CHECK_EQ(MusicTrackSetProperty(t, kSequenceTrackProperty_TrackLength, &time, sizeof(time)), noErr);
	CHECK_NEAR(length(t), 16, 0);
	SInt16 resolution = 0;
	size = sizeof(resolution);
	CHECK(MusicTrackGetProperty(t, kSequenceTrackProperty_TimeResolution, &resolution, &size) != noErr);
	CHECK_EQ(MusicTrackGetProperty(tempoOf(s), kSequenceTrackProperty_TimeResolution, &resolution, &size), noErr);
	CHECK_EQ(resolution, 480);
	CHECK(MusicTrackSetProperty(tempoOf(s), kSequenceTrackProperty_TimeResolution, &resolution, size) != noErr);
	CHECK(MusicTrackSetProperty(t, 99, &size, sizeof(size)) != noErr);

	/* destinations */
	AUNode node;
	MIDIEndpointRef endpoint;
	CHECK_EQ(MusicTrackGetDestNode(t, &node), kAudioToolboxErr_IllegalTrackDestination);
	CHECK_EQ(MusicTrackGetDestMIDIEndpoint(t, &endpoint), kAudioToolboxErr_IllegalTrackDestination);
	CHECK_EQ(MusicTrackSetDestMIDIEndpoint(t, 42), noErr);
	CHECK_EQ(MusicTrackGetDestMIDIEndpoint(t, &endpoint), noErr);
	CHECK_EQ(endpoint, 42);
	CHECK_EQ(MusicTrackSetDestMIDIEndpoint(tempoOf(s), 42), kAudioToolboxErr_IllegalTrackDestination);
	CHECK_EQ(MusicSequenceSetMIDIEndpoint(s, 43), noErr);
	CHECK_EQ(MusicTrackGetDestMIDIEndpoint(t, &endpoint), noErr);
	CHECK_EQ(endpoint, 43);
	CHECK_EQ(DisposeMusicSequence(s), noErr);
}

static void editing(void)
{
	MusicSequence s = make();
	MusicTrack a = newTrack(s), b = newTrack(s);
	auto fill = [&] {
		MusicTrackClear(a, 0, kMusicTimeStamp_EndOfTrack);
		MusicTrackClear(b, 0, kMusicTimeStamp_EndOfTrack);
		for (int i = 0; i < 4; i++)
			note(a, i, 60 + i, 0.5);
		note(b, 1, 80, 0.5);
	};
	fill();
	CHECK_EQ(MusicTrackMoveEvents(a, 1, 3, 1.5), noErr);
	CHECK_TRACK(a, "0:n0/60/64/0.5 2.5:n0/61/64/0.5 3:n0/63/64/0.5 3.5:n0/62/64/0.5");
	CHECK(MusicTrackMoveEvents(a, 0, 1, -1) != noErr);
	fill();
	CHECK_EQ(MusicTrackClear(a, 1, 3), noErr);
	CHECK_TRACK(a, "0:n0/60/64/0.5 3:n0/63/64/0.5");
	fill();
	CHECK_EQ(MusicTrackCut(a, 1, 3), noErr);
	CHECK_TRACK(a, "0:n0/60/64/0.5 1:n0/63/64/0.5");
	fill();
	CHECK_EQ(MusicTrackCopyInsert(a, 1, 3, b, 0.5), noErr);
	CHECK_TRACK(b, "0.5:n0/61/64/0.5 1.5:n0/62/64/0.5 3:n0/80/64/0.5");
	CHECK_EQ(MusicTrackMerge(a, 0, 2, b, 1), noErr);
	CHECK_TRACK(b, "0.5:n0/61/64/0.5 1:n0/60/64/0.5 1.5:n0/62/64/0.5 2:n0/61/64/0.5 3:n0/80/64/0.5");
	CHECK_EQ(MusicTrackCopyInsert(a, 0, 1, a, 4), noErr);
	CHECK_TRACK(a, "0:n0/60/64/0.5 1:n0/61/64/0.5 2:n0/62/64/0.5 3:n0/63/64/0.5 4:n0/60/64/0.5");
	CHECK_EQ(MusicTrackCopyInsert(a, 0, 1, tempoOf(s), 0), kAudioToolboxErr_InvalidEventType);
	CHECK(MusicTrackClear(a, 3, 1) != noErr);

	/* iterators */
	fill();
	MusicEventIterator x, y;
	CHECK_EQ(NewMusicEventIterator(a, &x), noErr);
	CHECK_EQ(NewMusicEventIterator(a, &y), noErr);
	auto at = [](MusicEventIterator it) {
		MusicTimeStamp time = -1;
		MusicEventIteratorGetEventInfo(it, &time, NULL, NULL, NULL);
		return time;
	};
	CHECK_EQ(MusicEventIteratorSeek(x, 0.5), noErr);
	CHECK_NEAR(at(x), 1, 0);
	CHECK_EQ(MusicEventIteratorSeek(y, 1), noErr);
	CHECK_EQ(MusicEventIteratorDeleteEvent(x), noErr);
	CHECK_NEAR(at(x), 2, 0);
	CHECK_NEAR(at(y), 2, 0);
	CHECK_EQ(MusicEventIteratorSetEventTime(x, 7), noErr);
	CHECK_NEAR(at(x), 7, 0);
	Boolean has = true;
	CHECK_EQ(MusicEventIteratorHasNextEvent(x, &has), noErr);
	CHECK(!has);
	const MIDIChannelMessage bend = { 0xe1, 0, 64, 0 };
	CHECK_EQ(MusicEventIteratorSetEventInfo(x, kMusicEventType_MIDIChannelMessage, &bend), noErr);
	CHECK_EQ(MusicEventIteratorSetEventInfo(x, 77, &bend), kAudioToolboxErr_InvalidEventType);
	CHECK_TRACK(a, "0:n0/60/64/0.5 3:n0/63/64/0.5 7:ce1/0/64");
	CHECK_EQ(MusicEventIteratorSeek(x, kMusicTimeStamp_EndOfTrack), noErr);
	CHECK_EQ(MusicEventIteratorDeleteEvent(x), kAudioToolboxErr_EndOfTrack);
	CHECK_EQ(MusicEventIteratorGetEventInfo(x, NULL, NULL, NULL, NULL), kAudioToolboxErr_EndOfTrack);
	CHECK_EQ(DisposeMusicEventIterator(x), noErr);
	CHECK_EQ(DisposeMusicEventIterator(y), noErr);

	fill();
	MusicTrackNewExtendedTempoEvent(tempoOf(s), 0, 60);
	MusicTrackNewExtendedTempoEvent(tempoOf(s), 1, 240);
	CHECK_EQ(MusicSequenceReverse(s), noErr);
	CHECK_TRACK(a, "0:n0/63/64/0.5 1:n0/62/64/0.5 2:n0/61/64/0.5 3:n0/60/64/0.5");
	CHECK_TRACK(tempoOf(s), "0:t240 2.5:t60");
	CHECK_EQ(DisposeMusicSequence(s), noErr);
}

static void tempo(void)
{
	MusicSequence s = make();
	Float64 v = 0;
	CHECK_EQ(MusicSequenceGetSecondsForBeats(s, 4, &v), noErr);
	CHECK_NEAR(v, 2, 1e-12);
	MusicTrackNewExtendedTempoEvent(tempoOf(s), 0, 60);
	MusicTrackNewExtendedTempoEvent(tempoOf(s), 4, 240);
	const Float64 beats[] = { 0, 2, 4, 8, 100 }, seconds[] = { 0, 2, 4, 5, 28 };
	for (int i = 0; i < 5; i++)
	{
		CHECK_EQ(MusicSequenceGetSecondsForBeats(s, beats[i], &v), noErr);
		CHECK_NEAR(v, seconds[i], 1e-9);
		CHECK_EQ(MusicSequenceGetBeatsForSeconds(s, seconds[i], &v), noErr);
		CHECK_NEAR(v, beats[i], 1e-9);
	}
	MusicSequenceType type = 0;
	CHECK_EQ(MusicSequenceGetSequenceType(s, &type), noErr);
	CHECK_EQ(type, kMusicSequenceType_Beats);
	CHECK_EQ(MusicSequenceSetSequenceType(s, kMusicSequenceType_Seconds), kAudioToolboxErr_InvalidSequenceType);
	CHECK_EQ(MusicTrackClear(tempoOf(s), 0, 100), noErr);
	CHECK_EQ(MusicSequenceSetSequenceType(s, 'what'), kAudioToolboxErr_InvalidSequenceType);
	CHECK_EQ(MusicSequenceSetSequenceType(s, kMusicSequenceType_Seconds), noErr);
	CHECK_EQ(MusicSequenceGetSecondsForBeats(s, 4, &v), noErr);
	CHECK_NEAR(v, 4, 1e-12);
	CHECK_EQ(MusicTrackNewExtendedTempoEvent(tempoOf(s), 0, 60), kAudioToolboxErr_InvalidEventType);
	CHECK_EQ(MusicSequenceSetSequenceType(s, kMusicSequenceType_Beats), noErr);

	/* 4/4, from beat 8 on 6/8 */
	UInt8 storage[sizeof(MIDIMetaEvent) + 4] = {};
	MIDIMetaEvent* meta = (MIDIMetaEvent*) storage;
	meta->metaEventType = 0x58;
	meta->dataLength = 4;
	memcpy(meta->data, "\6\3\30\10", 4);
	CHECK_EQ(MusicTrackNewMetaEvent(tempoOf(s), 8, meta), noErr);
	const struct { Float64 beats; SInt32 bar; UInt16 beat, sub; } places[] = { { 0, 1, 1, 0 }, { 5.25, 2, 2, 120 }, { 8, 3, 1, 0 }, { 10.5, 3, 6, 0 }, { 11.25, 4, 1, 240 } };
	for (const auto& p : places)
	{
		CABarBeatTime at;
		CHECK_EQ(MusicSequenceBeatsToBarBeatTime(s, p.beats, 480, &at), noErr);
		CHECK(at.bar == p.bar && at.beat == p.beat && at.subbeat == p.sub && at.subbeatDivisor == 480, "%g: %d %d %d", p.beats, int(at.bar), at.beat, at.subbeat);
		CHECK_EQ(MusicSequenceBarBeatTimeToBeats(s, &at, &v), noErr);
		CHECK_NEAR(v, p.beats, 1e-9);
	}
	CABarBeatTime at = {};
	CHECK(MusicSequenceBeatsToBarBeatTime(s, 0, 0, &at) != noErr);
	CHECK(MusicSequenceBarBeatTimeToBeats(s, &at, &v) != noErr);
	SInt8 fps;
	Byte ticks;
	MusicSequenceGetSMPTEResolution(MusicSequenceSetSMPTEResolution(25, 40), &fps, &ticks);
	CHECK(fps == -25 && ticks == 40);
	CHECK_EQ(DisposeMusicSequence(s), noErr);
}

static const UInt8 kFormat1[] = {
	'M','T','h','d', 0,0,0,6, 0,1, 0,3, 0,96,
	'M','T','r','k', 0,0,0,0x23,
	0, 0xff,3,4,'S','o','n','g',
	0, 0xff,0x58,4, 3,2,24,8,
	0, 0xff,0x51,3, 7,0xa1,0x20,			/* 120 */
	0x83,0, 0xff,0x51,3, 0x0f,0x42,0x40,	/* at 384 ticks: 60 */
	0, 0xff,0x2f,0,
	'j','u','n','k', 0,0,0,2, 1,2,
	'M','T','r','k', 0,0,0,0x15,
	0, 0xc1,5,
	0, 0x91,60,100,
	0x30, 62,90,					/* running status */
	0x30, 60,0,						/* ends with a velocity of 0 */
	0, 0x81,62,33,
	0x60, 0xff,0x2f,0,
	'M','T','r','k', 0,0,0,0x13,
	0, 0xf0,5, 0x7e,0x7f,9,1,0xf7,
	0, 0x92,40,1,					/* never ended */
	0x81,0x40, 0xff,0x2f,0,
	0, 0,							/* after the end */
};
static CFDataRef bytes(const UInt8* data, size_t size) { return CFDataCreate(NULL, data, size); }
static OSStatus load(MusicSequence s, const UInt8* data, size_t size, MusicSequenceLoadFlags flags = 0)
{
	CFDataRef d = bytes(data, size);
	OSStatus status = MusicSequenceFileLoadData(s, d, kMusicSequenceFile_MIDIType, flags);
	CFRelease(d);
	return status;
}

static void files(void)
{
	MusicSequence s = make();
	CHECK_EQ(load(s, kFormat1, sizeof(kFormat1)), noErr);
	CHECK_EQ(trackCount(s), 2);
	CHECK_TRACK(tempoOf(s), "0:m03/4 0:m58/4 0:t120 4:t60");
	CHECK_TRACK(trackAt(s, 0), "0:cc1/5/0 0:n1/60/100/1 0.5:n1/62/90/0.5");
	CHECK_TRACK(trackAt(s, 1), "0:r6 0:n2/40/1/2");
	CHECK_NEAR(length(trackAt(s, 0)), 2, 0);
	SInt16 resolution = 0;
	UInt32 size = sizeof(resolution);
	CHECK_EQ(MusicTrackGetProperty(tempoOf(s), kSequenceTrackProperty_TimeResolution, &resolution, &size), noErr);
	CHECK_EQ(resolution, 96);
	CFDictionaryRef info = MusicSequenceGetInfoDictionary(s);
	CFStringRef title = (CFStringRef) CFDictionaryGetValue(info, CFSTR(kAFInfoDictionary_Title));
	CHECK(title && CFEqual(title, CFSTR("Song")));
	CFRelease(info);

	/* out and in again */
	for (SInt16 res : { 0, 960 })
	{
		CFDataRef out = NULL;
		CHECK_EQ(MusicSequenceFileCreateData(s, kMusicSequenceFile_MIDIType, 0, res, &out), noErr);
		const UInt8* p = CFDataGetBytePtr(out);
		CHECK(!memcmp(p, "MThd\0\0\0\6\0\1\0\3", 12));
		CHECK_EQ(p[12] << 8 | p[13], res ? 960 : 96);
		MusicSequence copy = make();
		CHECK_EQ(MusicSequenceFileLoadData(copy, out, kMusicSequenceFile_AnyType, 0), noErr);
		CHECK_EQ(trackCount(copy), 2);
		CHECK(dump(tempoOf(copy)) == dump(tempoOf(s)));
		for (UInt32 i = 0; i < 2; i++)
			CHECK(dump(trackAt(copy, i)) == dump(trackAt(s, i)));
		CHECK_EQ(DisposeMusicSequence(copy), noErr);

		/* a file is only replaced when asked for */
		const std::string path = privateHome() + "/song.mid";
		CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*) path.data(), path.size(), false);
		unlink(path.c_str());
		CHECK_EQ(MusicSequenceFileCreate(s, url, kMusicSequenceFile_MIDIType, 0, res), noErr);
		CHECK(MusicSequenceFileCreate(s, url, kMusicSequenceFile_MIDIType, 0, res) != noErr);
		CHECK_EQ(MusicSequenceFileCreate(s, url, kMusicSequenceFile_MIDIType, kMusicSequenceFileFlags_EraseFile, res), noErr);
		copy = make();
		CHECK_EQ(MusicSequenceFileLoad(copy, url, 0, 0), noErr);
		CHECK(dump(trackAt(copy, 0)) == dump(trackAt(s, 0)));
		unlink(path.c_str());
		CHECK(MusicSequenceFileLoad(copy, url, 0, 0) != noErr);
		CFRelease(url);
		CFRelease(out);
		CHECK_EQ(DisposeMusicSequence(copy), noErr);
	}
	CFDataRef out = NULL;
	CHECK(MusicSequenceFileCreateData(s, kMusicSequenceFile_iMelodyType, 0, 0, &out) != noErr);
	CHECK(MusicSequenceFileCreateData(s, kMusicSequenceFile_MIDIType, 0, MusicSequenceSetSMPTEResolution(25, 40), &out) != noErr);
	CHECK_EQ(DisposeMusicSequence(s), noErr);

	/* by channels */
	s = make();
	CHECK_EQ(load(s, kFormat1, sizeof(kFormat1), kMusicSequenceLoadSMF_ChannelsToTracks), noErr);
	CHECK_EQ(trackCount(s), 3);
	CHECK_TRACK(trackAt(s, 0), "0:cc1/5/0 0:n1/60/100/1 0.5:n1/62/90/0.5");
	CHECK_TRACK(trackAt(s, 1), "0:n2/40/1/2");
	CHECK_EQ(DisposeMusicSequence(s), noErr);

	/* format 0 with a SMPTE time base is counted in seconds */
	const UInt8 smpte[] = { 'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0xe7,40, 'M','T','r','k', 0,0,0,13, 0x87,0x68, 0x90,60,64, 0x87,0x68, 0x80,60,0, 0,0xff,0x2f, 0 };
	UInt8 fixed[sizeof(smpte)];
	memcpy(fixed, smpte, sizeof(smpte));
	fixed[21] = sizeof(smpte) - 22;
	s = make();
	CHECK_EQ(load(s, fixed, sizeof(fixed)), noErr);
	MusicSequenceType type = 0;
	CHECK_EQ(MusicSequenceGetSequenceType(s, &type), noErr);
	CHECK_EQ(type, kMusicSequenceType_Seconds);
	CHECK_TRACK(trackAt(s, 0), "1:n0/60/64/1");
	CHECK_EQ(MusicSequenceFileCreateData(s, kMusicSequenceFile_MIDIType, 0, 0, &out), noErr);
	CHECK(CFDataGetBytePtr(out)[12] == 0xe7 && CFDataGetBytePtr(out)[13] == 40);
	CFRelease(out);
	CHECK_EQ(MusicSequenceSetSequenceType(s, kMusicSequenceType_Samples), noErr);
	CHECK_EQ(MusicSequenceFileCreateData(s, kMusicSequenceFile_MIDIType, 0, 0, &out), kAudioToolboxErr_InvalidSequenceType);
	CHECK_EQ(DisposeMusicSequence(s), noErr);
}

/* Files that are cut off or changed anywhere: an error leaves the sequence alone, and nothing crashes */
static void malformed(void)
{
	int accepted = 0, touched = 0;
	for (size_t cut = 0; cut < sizeof(kFormat1) - 2; cut++)
	{
		MusicSequence s = make();
		if (load(s, kFormat1, cut) == noErr)
			accepted++;
		else if (trackCount(s) || !dump(tempoOf(s)).empty())
			touched++;
		DisposeMusicSequence(s);
	}
	CHECK_EQ(accepted, 0);
	CHECK_EQ(touched, 0);
	unsigned seed = 1;
	for (int i = 0; i < 2000; i++)
	{
		std::vector<UInt8> data(kFormat1, kFormat1 + sizeof(kFormat1));
		for (int n = 0; n < 3; n++)
			data[rand_r(&seed) % data.size()] = rand_r(&seed);
		MusicSequence s = make();
		CFDataRef out = NULL;
		if (load(s, data.data(), data.size(), i & 1) == noErr && MusicSequenceFileCreateData(s, kMusicSequenceFile_MIDIType, 0, 0, &out) == noErr)
			CFRelease(out);
		DisposeMusicSequence(s);
	}
	CHECK(true);
}

static const FixtureComponent kPulse[] = { { "aumu", "puls", "Fixture: Pulse", "PulseFactory", 0x10000 } };
struct Playing
{
	MusicSequence s;
	MusicPlayer p = NULL;
	AUGraph g;
	AUNode out, synth;
	AudioUnit unit, device;
	Float64 at = 0;

	Playing()
	{
		s = make();
		CHECK_EQ(NewAUGraph(&g), noErr);
		const AudioComponentDescription a = { 'auou', 'genr', 'appl', 0, 0 }, b = { 'aumu', 'puls', kFixtureManufacturer, 0, 0 };
		CHECK_EQ(AUGraphAddNode(g, &a, &out), noErr);
		CHECK_EQ(AUGraphAddNode(g, &b, &synth), noErr);
		CHECK_EQ(AUGraphConnectNodeInput(g, synth, 0, out, 0), noErr);
		CHECK_EQ(AUGraphOpen(g), noErr);
		AudioComponentDescription d;
		CHECK_EQ(AUGraphNodeInfo(g, out, &d, &unit), noErr);
		CHECK_EQ(AUGraphNodeInfo(g, synth, &d, &device), noErr);
		CHECK_EQ(MusicSequenceSetAUGraph(s, g), noErr);
		CHECK_EQ(NewMusicPlayer(&p), noErr);
		CHECK_EQ(MusicPlayerStart(p), kAudioToolboxErr_NoSequence);
		CHECK_EQ(MusicPlayerSetSequence(p, s), noErr);
	}
	~Playing()
	{
		CHECK_EQ(DisposeMusicPlayer(p), noErr);
		CHECK_EQ(DisposeMusicSequence(s), noErr);
		CHECK_EQ(DisposeAUGraph(g), noErr);
	}
	/* positions of beginnings in the output, for velocity 64 */
	std::vector<size_t> run(size_t frames, UInt32 slice = 512)
	{
		Buffers b(2, frames);
		CHECK_EQ(renderAll(unit, b, slice, at), noErr);
		at += frames;
		std::vector<size_t> on;
		for (size_t i = 0; i < frames; i++)
			if (b[0][i] > 0.4f)
				on.push_back(i);
		return on;
	}
	std::string log()
	{
		static FixtureEventLog l;
		UInt32 size = sizeof(l);
		CHECK_EQ(AudioUnitGetProperty(device, kFixtureProperty_EventLog, kAudioUnitScope_Global, 0, &l, &size), noErr);
		CHECK_EQ(AudioUnitSetProperty(device, kFixtureProperty_EventLog, kAudioUnitScope_Global, 0, &size, sizeof(size)), noErr);
		std::string rv;
		for (UInt32 i = 0; i < l.count; i++)
			rv += (rv.empty() ? "" : " ") + std::to_string(l.events[i].kind) + "/" + std::to_string(l.events[i].a);
		return rv;
	}
};
#define CHECK_ONSETS(got, ...) do { const std::vector<size_t> got_ = (got), want_ = { __VA_ARGS__ }; std::string text_; for (size_t v_ : got_) text_ += std::to_string(v_) + " "; CHECK(got_ == want_, "%s", text_.c_str()); } while (0)

/* 44100 Hz and 120 bpm: a beat is 22050 frames */
static void playing(void)
{
	installComponent("Pulse", kPulse, 1);
	{
		Playing x;
		MusicTrack t = newTrack(x.s);
		note(t, 0, 60, 1);
		note(t, 1, 61, 0.25);
		note(t, 1.5, 62, 0.25);
		const MIDIChannelMessage control = { 0xb0, 7, 100, 0 };
		CHECK_EQ(MusicTrackNewMIDIChannelEvent(t, 0, &control), noErr);
		CHECK_EQ(MusicPlayerStart(x.p), noErr);
		CHECK_EQ(MusicPlayerStart(x.p), kAudioToolboxErr_InvalidPlayerState);
		CHECK_EQ(MusicPlayerSetSequence(x.p, NULL), kAudioToolboxErr_InvalidPlayerState);
		Boolean flag = false;
		CHECK_EQ(MusicPlayerIsPlaying(x.p, &flag), noErr);
		CHECK(flag);
		CHECK_EQ(AUGraphIsRunning(x.g, &flag), noErr);
		CHECK(flag);
		CHECK_ONSETS(x.run(44100), 0, 22050, 33075);
		std::string log = x.log();
		/* the end of a note goes before what starts at the same time */
		CHECK(log == "1/60 5/7 2/60 1/61 2/61 1/62 2/62", "%s", log.c_str());
		CHECK_EQ(MusicPlayerStop(x.p), noErr);
		CHECK_EQ(AUGraphIsRunning(x.g, &flag), noErr);
		CHECK(!flag);
		MusicTimeStamp time = 0;
		CHECK_EQ(MusicPlayerGetTime(x.p, &time), noErr);
		CHECK(time <= 2.0001);

		/* from the middle, at another tempo and rate; slices of any size */
		CHECK_EQ(MusicPlayerSetTime(x.p, 0.5), noErr);
		CHECK_EQ(MusicPlayerSetPlayRateScalar(x.p, 0.5), noErr);
		CHECK_EQ(MusicPlayerSetPlayRateScalar(x.p, 0), kAudio_ParamError);
		CHECK_EQ(MusicTrackNewExtendedTempoEvent(tempoOf(x.s), 1, 240), noErr);
		CHECK_EQ(MusicPlayerStart(x.p), noErr);
		CHECK_ONSETS(x.run(44100, 333), 22050, 33075);
		CHECK_EQ(MusicPlayerStop(x.p), noErr);
		x.log();

		/* what still sounds is ended by a stop, and by a jump */
		CHECK_EQ(MusicPlayerSetTime(x.p, 0), noErr);
		CHECK_EQ(MusicPlayerSetPlayRateScalar(x.p, 1), noErr);
		CHECK_EQ(MusicPlayerStart(x.p), noErr);
		CHECK_ONSETS(x.run(512), 0);
		CHECK_EQ(MusicPlayerSetTime(x.p, 0), noErr);
		CHECK_ONSETS(x.run(512), 0);
		CHECK_EQ(MusicPlayerStop(x.p), noErr);
		log = x.log();
		CHECK(log == "1/60 5/7 2/60 1/60 5/7 2/60", "%s", log.c_str());

		/* edits while it plays */
		CHECK_EQ(MusicPlayerSetTime(x.p, 0), noErr);
		CHECK_EQ(MusicPlayerStart(x.p), noErr);
		x.run(512);
		CHECK_EQ(MusicTrackClear(t, 0, 100), noErr);
		CHECK_EQ(note(t, 0.5, 70), noErr);
		MusicTrack added = newTrack(x.s);
		CHECK_EQ(note(added, 0.7, 71), noErr);
		CHECK_ONSETS(x.run(22050 - 512), 11025 - 512, 15435 - 512);
		CHECK_EQ(MusicSequenceDisposeTrack(x.s, added), noErr);
		CHECK_ONSETS(x.run(1024));
	}
	{
		/* loops, offset, mute, solo */
		Playing x;
		MusicTrack a = newTrack(x.s), b = newTrack(x.s);
		note(a, 0, 60, 0.1);
		note(a, 1, 61, 0.1);
		Float64 end = 1.5, offset = 0.2;
		MusicTrackLoopInfo loop = { 0.5, 3 };
		CHECK_EQ(MusicTrackSetProperty(a, kSequenceTrackProperty_TrackLength, &end, sizeof(end)), noErr);
		CHECK_EQ(MusicTrackSetProperty(a, kSequenceTrackProperty_LoopInfo, &loop, sizeof(loop)), noErr);
		note(b, 0, 80, 0.1);
		CHECK_EQ(MusicTrackSetProperty(b, kSequenceTrackProperty_OffsetTime, &offset, sizeof(offset)), noErr);
		CHECK_EQ(MusicPlayerStart(x.p), noErr);
		CHECK_ONSETS(x.run(88200), 0, 4410, 22050, 33075, 44100);
		CHECK_EQ(MusicPlayerSetTime(x.p, 0), noErr);
		Boolean on = true, off = false;
		CHECK_EQ(MusicTrackSetProperty(a, kSequenceTrackProperty_MuteStatus, &on, 1), noErr);
		CHECK_ONSETS(x.run(44100), 4410);
		CHECK_EQ(MusicPlayerSetTime(x.p, 0), noErr);
		CHECK_EQ(MusicTrackSetProperty(a, kSequenceTrackProperty_MuteStatus, &off, 1), noErr);
		CHECK_EQ(MusicTrackSetProperty(a, kSequenceTrackProperty_SoloStatus, &on, 1), noErr);
		CHECK_ONSETS(x.run(22050), 0);
		/* without an end */
		loop.numberOfLoops = 0;
		CHECK_EQ(MusicTrackSetProperty(a, kSequenceTrackProperty_LoopInfo, &loop, sizeof(loop)), noErr);
		CHECK_EQ(MusicPlayerSetTime(x.p, 1000), noErr);
		CHECK_ONSETS(x.run(33075), 0, 11025, 22050);
	}
}

struct User { std::vector<Float64> times; MusicPlayer stop = NULL; int slices = 0; };
static void userEvent(void* data, MusicSequence, MusicTrack, MusicTimeStamp time, const MusicEventUserData* event, MusicTimeStamp from, MusicTimeStamp to)
{
	User* u = (User*) data;
	CHECK(event->length == 1 && event->data[0] == 9);
	CHECK(time >= from && time < to);
	u->times.push_back(time);
	if (u->stop)
		CHECK_EQ(MusicPlayerStop(u->stop), noErr);
}

static void otherEvents(void)
{
	installComponent("Pulse", kPulse, 1);
	Playing x;
	MusicTrack t = newTrack(x.s);
	ExtendedNoteOnEvent e = {};
	e.duration = 0.25;
	e.extendedParams.argCount = 2;
	e.extendedParams.mPitch = 60.5;
	e.extendedParams.mVelocity = 64;
	CHECK_EQ(MusicTrackNewExtendedNoteEvent(t, 0.5, &e), noErr);
	e.extendedParams.argCount = 1;
	CHECK(MusicTrackNewExtendedNoteEvent(t, 0.5, &e) != noErr);
	UInt8 raw[16] = {};
	((MIDIRawData*) raw)->length = 6;
	memcpy(((MIDIRawData*) raw)->data, "\xf0\x7e\x7f\x09\x01\xf7", 6);
	CHECK_EQ(MusicTrackNewMIDIRawDataEvent(t, 0.25, (MIDIRawData*) raw), noErr);
	const MusicEventUserData data = { 1, { 9 } };
	CHECK_EQ(MusicTrackNewUserEvent(t, 0.75, &data), noErr);
	CHECK_EQ(MusicTrackNewUserEvent(t, 1.75, &data), noErr);
	User u;
	CHECK_EQ(MusicSequenceSetUserCallback(x.s, userEvent, &u), noErr);
	CHECK_EQ(MusicPlayerStart(x.p), noErr);
	CHECK_ONSETS(x.run(33075), 11025);
	std::string log = x.log();
	CHECK(log == "8/6 3/6050 4/0", "%s", log.c_str());
	CHECK_EQ(u.times.size(), 1);
	/* a callback may stop the player */
	u.stop = x.p;
	x.run(22050);
	CHECK_EQ(u.times.size(), 2);
	Boolean flag = true;
	CHECK_EQ(MusicPlayerIsPlaying(x.p, &flag), noErr);
	CHECK(!flag);
	CHECK_EQ(MusicSequenceSetUserCallback(x.s, NULL, NULL), noErr);

	/* destinations by node, and none */
	CHECK_EQ(MusicTrackSetDestNode(t, 999), kAUGraphErr_NodeNotFound);
	CHECK_EQ(MusicTrackSetDestNode(t, x.synth), noErr);
	AUNode node = 0;
	CHECK_EQ(MusicTrackGetDestNode(t, &node), noErr);
	CHECK_EQ(node, x.synth);
}

/* Automation of a filter between the synthesizer and the output */
static void automation(void)
{
	installComponent("Pulse", kPulse, 1);
	Playing x;
	const AudioComponentDescription d = { 'aufx', 'dely', 'appl', 0, 0 };
	AUNode delay;
	AudioUnit unit;
	CHECK_EQ(AUGraphDisconnectNodeInput(x.g, x.out, 0), noErr);
	CHECK_EQ(AUGraphAddNode(x.g, &d, &delay), noErr);
	CHECK_EQ(AUGraphConnectNodeInput(x.g, x.synth, 0, delay, 0), noErr);
	CHECK_EQ(AUGraphConnectNodeInput(x.g, delay, 0, x.out, 0), noErr);
	CHECK_EQ(AUGraphNodeInfo(x.g, delay, NULL, &unit), noErr);
	MusicTrack t = newTrack(x.s);
	CHECK_EQ(MusicTrackSetDestNode(t, delay), noErr);
	UInt32 on = 1;
	CHECK_EQ(MusicTrackSetProperty(t, kSequenceTrackProperty_AutomatedParameters, &on, sizeof(on)), noErr);
	CHECK_EQ(note(t, 0, 60), kAudioToolboxErr_InvalidEventType);
	ParameterEvent p = { kDelayParam_WetDryMix, kAudioUnitScope_Global, 0, 0 };
	CHECK_EQ(MusicTrackNewParameterEvent(t, 0, &p), noErr);
	p.value = 100;
	CHECK_EQ(MusicTrackNewParameterEvent(t, 1, &p), noErr);
	CHECK_EQ(MusicPlayerStart(x.p), noErr);
	Float32 value = -1;
	for (int i = 1; i <= 4; i++)
	{
		x.run(22050 / 4 + (i & 1));
		CHECK_EQ(AudioUnitGetParameter(unit, kDelayParam_WetDryMix, kAudioUnitScope_Global, 0, &value), noErr);
		CHECK_NEAR(value, 25 * i, 2.5);
	}
	x.run(1024);
	CHECK_EQ(AudioUnitGetParameter(unit, kDelayParam_WetDryMix, kAudioUnitScope_Global, 0, &value), noErr);
	CHECK_NEAR(value, 100, 0);
}

struct Received { std::atomic<int> count { 0 }; struct { UInt8 bytes[3]; UInt64 time; } list[64]; };
static void receive(const MIDIPacketList* packets, void* user, void*)
{
	Received* r = (Received*) user;
	const MIDIPacket* p = packets->packet;
	for (UInt32 i = 0; i < packets->numPackets; i++, p = MIDIPacketNext(p))
	{
		const int n = r->count;
		if (n >= 64)
			return;
		memcpy(r->list[n].bytes, p->data, 3);
		r->list[n].time = p->timeStamp;
		r->count = n + 1;
	}
}

/* To an endpoint, without any graph */
static void endpoint(void)
{
	static Received got;
	MIDIClientRef client;
	MIDIEndpointRef destination;
	CHECK_EQ(MIDIClientCreate(CFSTR("test"), NULL, NULL, &client), noErr);
	CHECK_EQ(MIDIDestinationCreate(client, CFSTR("in"), receive, &got, &destination), noErr);
	MusicSequence s = make();
	MusicTrack t = newTrack(s);
	for (int i = 0; i < 5; i++)
		note(t, i * 0.25, 60 + i, 0.125);
	note(t, 1.5, 90, 1000);
	CHECK_EQ(MusicSequenceSetMIDIEndpoint(s, destination), noErr);
	MusicPlayer p;
	CHECK_EQ(NewMusicPlayer(&p), noErr);
	CHECK_EQ(MusicPlayerSetSequence(p, s), noErr);
	UInt64 host = 0, begin = AudioGetCurrentHostTime();
	CHECK_EQ(MusicPlayerGetHostTimeForBeats(p, 0, &host), kAudioToolboxErr_InvalidPlayerState);
	CHECK_EQ(MusicPlayerStart(p), noErr);
	CHECK_EQ(MusicPlayerGetHostTimeForBeats(p, 1, &host), noErr);
	CHECK_NEAR(AudioConvertHostTimeToNanos(host - begin) * 1e-9, 0.5, 0.05);
	MusicTimeStamp time = 0, last = 0;
	CHECK_EQ(MusicPlayerGetBeatsForHostTime(p, host, &time), noErr);
	CHECK_NEAR(time, 1, 1e-3);
	while (AudioConvertHostTimeToNanos(AudioGetCurrentHostTime() - begin) < 1000000000ull)
	{
		CHECK_EQ(MusicPlayerGetTime(p, &time), noErr);
		CHECK(time >= last);
		last = time;
		usleep(20000);
	}
	CHECK_NEAR(last, 1.95, 0.15);
	CHECK_EQ(MusicPlayerStop(p), noErr);
	for (int i = 0; i < 100 && got.count < 12; i++)
		usleep(5000);
	CHECK_EQ(got.count, 12);
	for (int i = 0; i < 10; i++)
	{
		CHECK_EQ(got.list[i].bytes[0], i & 1 ? 0x80 : 0x90);
		CHECK_EQ(got.list[i].bytes[1], 60 + i / 2);
		CHECK_NEAR(AudioConvertHostTimeToNanos(got.list[i].time - got.list[0].time) * 1e-9, i * 0.0625, 1e-4);
	}
	CHECK(got.list[10].bytes[0] == 0x90 && got.list[11].bytes[0] == 0x80 && got.list[11].bytes[1] == 90);
	/* a sequence that goes away is let go */
	CHECK_EQ(MusicPlayerStart(p), noErr);
	CHECK_EQ(DisposeMusicSequence(s), noErr);
	CHECK_EQ(MusicPlayerGetSequence(p, &s), kAudioToolboxErr_NoSequence);
	Boolean flag = true;
	CHECK_EQ(MusicPlayerIsPlaying(p, &flag), noErr);
	CHECK(!flag);
	CAShow(p);
	CHECK_EQ(DisposeMusicPlayer(p), noErr);
	CHECK_EQ(MIDIClientDispose(client), noErr);
}

int main(void)
{
	privateHome();
	CASE(tracks);
	CASE(properties);
	CASE(editing);
	CASE(tempo);
	CASE(files);
	CASE(malformed);
	CASE(playing);
	CASE(otherEvents);
	CASE(automation);
	CASE(endpoint);
	return CHECK_DONE();
}
