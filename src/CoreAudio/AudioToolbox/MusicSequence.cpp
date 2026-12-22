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

#include "MusicSequence.h"
#include "Show.h"
#include <AudioToolbox/AudioFile.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

// MARK: Events

static const size_t kNoteParamsHeader = offsetof(MusicDeviceNoteParams, mControls);

size_t MusicEvent::size(MusicEventType type, const void* data)
{
	switch (type)
	{
		case kMusicEventType_ExtendedNote:
		{
			const ExtendedNoteOnEvent* e = static_cast<const ExtendedNoteOnEvent*>(data);
			// pitch and velocity count as arguments
			if (e->extendedParams.argCount < 2 || e->extendedParams.argCount > 1024 || !(e->duration >= 0))
				return 0;
			return offsetof(ExtendedNoteOnEvent, extendedParams) + kNoteParamsHeader + (e->extendedParams.argCount - 2) * sizeof(NoteParamsControlValue);
		}
		case kMusicEventType_ExtendedTempo:
			return static_cast<const ExtendedTempoEvent*>(data)->bpm > 0 && std::isfinite(static_cast<const ExtendedTempoEvent*>(data)->bpm) ? sizeof(ExtendedTempoEvent) : 0;
		case kMusicEventType_User:
			return offsetof(MusicEventUserData, data) + static_cast<const MusicEventUserData*>(data)->length;
		case kMusicEventType_Meta:
			return offsetof(MIDIMetaEvent, data) + static_cast<const MIDIMetaEvent*>(data)->dataLength;
		case kMusicEventType_MIDINoteMessage:
		{
			const MIDINoteMessage* m = static_cast<const MIDINoteMessage*>(data);
			return m->channel < 16 && m->note < 128 && m->velocity < 128 && m->releaseVelocity < 128 && m->duration >= 0 ? sizeof(MIDINoteMessage) : 0;
		}
		case kMusicEventType_MIDIChannelMessage:
		{
			const MIDIChannelMessage* m = static_cast<const MIDIChannelMessage*>(data);
			return m->status >= 0x80 && m->status < 0xf0 && m->data1 < 128 && m->data2 < 128 ? sizeof(MIDIChannelMessage) : 0;
		}
		case kMusicEventType_MIDIRawData:
			return offsetof(MIDIRawData, data) + static_cast<const MIDIRawData*>(data)->length;
		case kMusicEventType_Parameter:
			return sizeof(ParameterEvent);
		case kMusicEventType_AUPreset:
			return static_cast<const AUPresetEvent*>(data)->preset ? sizeof(AUPresetEvent) : 0;
	}
	return 0;
}

MusicEvent::MusicEvent(MusicTimeStamp time, MusicEventType type, const void* source)
	: time(time), type(type), data(static_cast<const UInt8*>(source), static_cast<const UInt8*>(source) + size(type, source))
{
	if (type == kMusicEventType_AUPreset)
		CFRetain(as<AUPresetEvent>().preset);
}

MusicEvent::MusicEvent(const MusicEvent& other) : time(other.time), type(other.type), data(other.data)
{
	if (type == kMusicEventType_AUPreset)
		CFRetain(as<AUPresetEvent>().preset);
}

MusicEvent::~MusicEvent()
{
	if (type == kMusicEventType_AUPreset)
		CFRelease(as<AUPresetEvent>().preset);
}

Float64 MusicEvent::duration() const
{
	return type == kMusicEventType_MIDINoteMessage ? as<MIDINoteMessage>().duration : type == kMusicEventType_ExtendedNote ? as<ExtendedNoteOnEvent>().duration : 0;
}

// MARK: Tracks

OpaqueMusicTrack::~OpaqueMusicTrack()
{
	for (OpaqueMusicEventIterator* i : iterators)
		i->track = nullptr;
}

OpaqueMusicTrack::Position OpaqueMusicTrack::insert(MusicEvent&& event)
{
	generation++;
	Position at = events.end();
	while (at != events.begin() && std::prev(at)->time > event.time)
		--at;
	return events.insert(at, std::move(event));
}

OpaqueMusicTrack::Position OpaqueMusicTrack::erase(Position at)
{
	generation++;
	const Position next = std::next(at);
	for (OpaqueMusicEventIterator* i : iterators)
		if (i->at == at)
			i->at = next;
	return events.erase(at);
}

OpaqueMusicTrack::Position OpaqueMusicTrack::firstAt(MusicTimeStamp time)
{
	return std::find_if(events.begin(), events.end(), [time](const MusicEvent& e) { return e.time >= time; });
}

MusicTimeStamp OpaqueMusicTrack::length() const
{
	if (fixedLength >= 0)
		return fixedLength;
	MusicTimeStamp end = 0;
	for (const MusicEvent& e : events)
		end = std::max(end, e.time + e.duration());
	return end;
}

// MARK: Sequences

static std::mutex g_sequencesMutex;
static std::set<void*> g_sequences;

OpaqueMusicSequence::OpaqueMusicSequence() : tempo(this, true)
{
	std::lock_guard<std::mutex> l(g_sequencesMutex);
	g_sequences.insert(this);
}

OpaqueMusicSequence::~OpaqueMusicSequence()
{
	setGraph(nullptr, false);
	std::lock_guard<std::mutex> l(g_sequencesMutex);
	g_sequences.erase(this);
}

void OpaqueMusicSequence::setGraph(AUGraph newGraph, bool owned)
{
	if (graph && ownsGraph && graph != newGraph)
		DisposeAUGraph(graph);
	graph = newGraph;
	ownsGraph = owned;
	structure++;
	for (const auto& t : tracks)
		t->node = 0;
}

OpaqueMusicTrack* OpaqueMusicSequence::newTrack()
{
	structure++;
	tracks.emplace_back(new OpaqueMusicTrack(this));
	return tracks.back().get();
}

const std::vector<OpaqueMusicSequence::TempoStep>& OpaqueMusicSequence::tempoMap()
{
	if (m_map.empty() || m_mapGeneration != tempo.generation)
	{
		m_mapGeneration = tempo.generation;
		m_map.assign(1, { 0, 0, type == kMusicSequenceType_Beats ? 120.0 : 60.0 });
		for (const MusicEvent& e : tempo.events)
		{
			if (e.type != kMusicEventType_ExtendedTempo)
				continue;
			const TempoStep last = m_map.back();
			if (e.time > last.beats)
				m_map.push_back({ e.time, last.seconds + (e.time - last.beats) * 60 / last.bpm, e.as<ExtendedTempoEvent>().bpm });
			else
				m_map.back().bpm = e.as<ExtendedTempoEvent>().bpm;
		}
	}
	return m_map;
}

Float64 OpaqueMusicSequence::secondsForBeats(MusicTimeStamp beats)
{
	const std::vector<TempoStep>& map = tempoMap();
	size_t i = map.size() - 1;
	while (i && map[i].beats > beats)
		i--;
	return map[i].seconds + (beats - map[i].beats) * 60 / map[i].bpm;
}

MusicTimeStamp OpaqueMusicSequence::beatsForSeconds(Float64 seconds)
{
	const std::vector<TempoStep>& map = tempoMap();
	size_t i = map.size() - 1;
	while (i && map[i].seconds > seconds)
		i--;
	return map[i].beats + (seconds - map[i].seconds) * map[i].bpm / 60;
}

MusicTimeStamp OpaqueMusicSequence::length()
{
	MusicTimeStamp end = 0;
	for (const auto& t : tracks)
		end = std::max(end, t->length() + t->offset);
	return end;
}

// MARK: The API of sequences

typedef std::lock_guard<std::recursive_mutex> Guard;

OSStatus NewMusicSequence(MusicSequence* out)
{
	if (!out)
		return kAudio_ParamError;
	*out = new OpaqueMusicSequence;
	return noErr;
}

OSStatus DisposeMusicSequence(MusicSequence sequence)
{
	if (!sequence)
		return kAudio_ParamError;
	forgetSequence(sequence);
	delete sequence;
	return noErr;
}

OSStatus MusicSequenceNewTrack(MusicSequence sequence, MusicTrack* out)
{
	if (!sequence || !out)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	*out = sequence->newTrack();
	return noErr;
}

OSStatus MusicSequenceDisposeTrack(MusicSequence sequence, MusicTrack track)
{
	if (!sequence || !track)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	auto it = std::find_if(sequence->tracks.begin(), sequence->tracks.end(), [track](const std::unique_ptr<OpaqueMusicTrack>& t) { return t.get() == track; });
	if (it == sequence->tracks.end())
		return kAudioToolboxErr_TrackNotFound;
	sequence->tracks.erase(it);
	sequence->structure++;
	return noErr;
}

OSStatus MusicSequenceGetTrackCount(MusicSequence sequence, UInt32* out)
{
	if (!sequence || !out)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	*out = sequence->tracks.size();
	return noErr;
}

OSStatus MusicSequenceGetIndTrack(MusicSequence sequence, UInt32 index, MusicTrack* out)
{
	if (!sequence || !out)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	if (index >= sequence->tracks.size())
		return kAudioToolboxErr_TrackIndexError;
	*out = sequence->tracks[index].get();
	return noErr;
}

OSStatus MusicSequenceGetTrackIndex(MusicSequence sequence, MusicTrack track, UInt32* out)
{
	if (!sequence || !track || !out)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	for (size_t i = 0; i < sequence->tracks.size(); i++)
		if (sequence->tracks[i].get() == track)
		{
			*out = i;
			return noErr;
		}
	return kAudioToolboxErr_TrackNotFound;
}

OSStatus MusicSequenceGetTempoTrack(MusicSequence sequence, MusicTrack* out)
{
	if (!sequence || !out)
		return kAudio_ParamError;
	*out = &sequence->tempo;
	return noErr;
}

OSStatus MusicSequenceSetAUGraph(MusicSequence sequence, AUGraph graph)
{
	if (!sequence)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	if (graph != sequence->graph)
		sequence->setGraph(graph, false);
	return noErr;
}

OSStatus MusicSequenceGetAUGraph(MusicSequence sequence, AUGraph* out)
{
	if (!sequence || !out)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	// a sequence that was not given a graph makes its own
	if (!sequence->graph)
	{
		AUGraph graph = makeDefaultGraph();
		if (!graph)
			return kAudioToolboxError_NoTrackDestination;
		sequence->setGraph(graph, true);
	}
	*out = sequence->graph;
	return noErr;
}

OSStatus MusicSequenceSetMIDIEndpoint(MusicSequence sequence, MIDIEndpointRef endpoint)
{
	if (!sequence)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	sequence->structure++;
	for (const auto& t : sequence->tracks)
	{
		t->endpoint = endpoint;
		t->node = 0;
	}
	return noErr;
}

OSStatus MusicSequenceSetSequenceType(MusicSequence sequence, MusicSequenceType type)
{
	if (!sequence)
		return kAudio_ParamError;
	if (type != kMusicSequenceType_Beats && type != kMusicSequenceType_Seconds && type != kMusicSequenceType_Samples)
		return kAudioToolboxErr_InvalidSequenceType;
	Guard l(sequence->mutex);
	// time that is not counted in beats has no tempo
	if (type != kMusicSequenceType_Beats && std::any_of(sequence->tempo.events.begin(), sequence->tempo.events.end(), [](const MusicEvent& e) { return e.type == kMusicEventType_ExtendedTempo; }))
		return kAudioToolboxErr_InvalidSequenceType;
	sequence->type = type;
	sequence->tempo.generation++;
	return noErr;
}

OSStatus MusicSequenceGetSequenceType(MusicSequence sequence, MusicSequenceType* out)
{
	if (!sequence || !out)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	*out = sequence->type;
	return noErr;
}

OSStatus MusicSequenceSetUserCallback(MusicSequence sequence, MusicSequenceUserCallback callback, void* user)
{
	if (!sequence)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	sequence->callback = callback;
	sequence->callbackData = user;
	return noErr;
}

OSStatus MusicSequenceGetSecondsForBeats(MusicSequence sequence, MusicTimeStamp beats, Float64* out)
{
	if (!sequence || !out)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	*out = sequence->secondsForBeats(beats);
	return noErr;
}

OSStatus MusicSequenceGetBeatsForSeconds(MusicSequence sequence, Float64 seconds, MusicTimeStamp* out)
{
	if (!sequence || !out)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	*out = sequence->beatsForSeconds(seconds);
	return noErr;
}

// Turned around in time, the end of an event becomes its beginning
OSStatus MusicSequenceReverse(MusicSequence sequence)
{
	if (!sequence)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	if (sequence->type != kMusicSequenceType_Beats)
		return kAudioToolboxErr_InvalidSequenceType;
	const MusicTimeStamp end = sequence->length();
	for (const auto& t : sequence->tracks)
	{
		std::list<MusicEvent> old;
		old.swap(t->events);
		for (OpaqueMusicEventIterator* i : t->iterators)
			i->at = t->events.end();
		for (auto e = old.rbegin(); e != old.rend(); ++e)
		{
			MusicEvent reversed(*e);
			reversed.time = std::max(0.0, end - e->time - e->duration());
			t->insert(std::move(reversed));
		}
	}
	// a tempo lasts until the next one, so each step gets the tempo that preceded it
	std::vector<std::pair<MusicTimeStamp, Float64>> steps;
	OpaqueMusicTrack& tempo = sequence->tempo;
	for (auto e = tempo.events.begin(); e != tempo.events.end();)
	{
		if (e->type != kMusicEventType_ExtendedTempo)
		{
			++e;
			continue;
		}
		if (e->time < end)
			steps.push_back({ e->time, e->as<ExtendedTempoEvent>().bpm });
		e = tempo.erase(e);
	}
	if (!steps.empty() && steps[0].first > 0)
		steps.insert(steps.begin(), { 0, 120 });
	for (size_t i = steps.size(); i-- > 0;)
	{
		const ExtendedTempoEvent t = { steps[i].second };
		tempo.insert(MusicEvent(i + 1 < steps.size() ? end - steps[i + 1].first : 0, kMusicEventType_ExtendedTempo, &t));
	}
	return noErr;
}

// MARK: Bars and beats

namespace {
struct Meter
{
	MusicTimeStamp start;
	SInt64 bar;		// number of bars before it
	int beatsPerBar;
	Float64 beat;	// length of one, in quarter notes
};
}

// Time signatures are meta events of the tempo track; without any it is 4/4
static std::vector<Meter> meters(const OpaqueMusicSequence& sequence)
{
	std::vector<Meter> list = { { 0, 0, 4, 1 } };
	for (const MusicEvent& e : sequence.tempo.events)
	{
		if (e.type != kMusicEventType_Meta || e.as<MIDIMetaEvent>().metaEventType != 0x58 || e.as<MIDIMetaEvent>().dataLength < 2)
			continue;
		const UInt8* data = e.as<MIDIMetaEvent>().data;
		if (!data[0] || data[1] > 7)
			continue;
		const Meter& last = list.back();
		// a signature starts a new bar
		const SInt64 bars = SInt64(std::ceil((e.time - last.start) / (last.beatsPerBar * last.beat) - 1e-9));
		const Meter next = { e.time, last.bar + bars, data[0], 4.0 / (1 << data[1]) };
		if (e.time > last.start)
			list.push_back(next);
		else
			list.back() = next;
	}
	return list;
}

OSStatus MusicSequenceBeatsToBarBeatTime(MusicSequence sequence, MusicTimeStamp beats, UInt32 divisor, CABarBeatTime* out)
{
	if (!sequence || !out || !divisor || divisor > 0xffff || !(beats >= 0))
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	const std::vector<Meter> list = meters(*sequence);
	size_t i = list.size() - 1;
	while (i && list[i].start > beats)
		i--;
	const Meter& m = list[i];
	const SInt64 subbeats = SInt64(std::floor((beats - m.start) / m.beat * divisor + 1e-9)), beat = subbeats / divisor;
	out->bar = SInt32(m.bar + beat / m.beatsPerBar + 1);
	out->beat = UInt16(beat % m.beatsPerBar + 1);
	out->subbeat = UInt16(subbeats % divisor);
	out->subbeatDivisor = divisor;
	out->reserved = 0;
	return noErr;
}

OSStatus MusicSequenceBarBeatTimeToBeats(MusicSequence sequence, const CABarBeatTime* in, MusicTimeStamp* out)
{
	if (!sequence || !in || !out || in->bar < 1 || in->beat < 1 || !in->subbeatDivisor)
		return kAudio_ParamError;
	Guard l(sequence->mutex);
	const std::vector<Meter> list = meters(*sequence);
	size_t i = list.size() - 1;
	while (i && list[i].bar > in->bar - 1)
		i--;
	const Meter& m = list[i];
	*out = m.start + ((in->bar - 1 - m.bar) * m.beatsPerBar + in->beat - 1 + Float64(in->subbeat) / in->subbeatDivisor) * m.beat;
	return noErr;
}

// MARK: Files

OSStatus MusicSequenceFileLoadData(MusicSequence sequence, CFDataRef data, MusicSequenceFileTypeID hint, MusicSequenceLoadFlags flags)
{
	if (!sequence || !data)
		return kAudio_ParamError;
	if (hint != kMusicSequenceFile_AnyType && hint != kMusicSequenceFile_MIDIType)
		return kAudioFileUnsupportedFileTypeError;
	Guard l(sequence->mutex);
	return readMIDIFile(*sequence, CFDataGetBytePtr(data), CFDataGetLength(data), flags & kMusicSequenceLoadSMF_ChannelsToTracks);
}

OSStatus MusicSequenceFileLoad(MusicSequence sequence, CFURLRef url, MusicSequenceFileTypeID hint, MusicSequenceLoadFlags flags)
{
	if (!sequence || !url)
		return kAudio_ParamError;
	CFReadStreamRef stream = CFReadStreamCreateWithFile(nullptr, url);
	if (!stream || !CFReadStreamOpen(stream))
	{
		if (stream)
			CFRelease(stream);
		return kAudioFileFileNotFoundError;
	}
	CFMutableDataRef data = CFDataCreateMutable(nullptr, 0);
	UInt8 buffer[16384];
	CFIndex count;
	while ((count = CFReadStreamRead(stream, buffer, sizeof(buffer))) > 0)
		CFDataAppendBytes(data, buffer, count);
	CFReadStreamClose(stream);
	CFRelease(stream);
	OSStatus status = count < 0 ? OSStatus(kAudioFileUnspecifiedError) : MusicSequenceFileLoadData(sequence, data, hint, flags);
	CFRelease(data);
	return status;
}

OSStatus MusicSequenceFileCreateData(MusicSequence sequence, MusicSequenceFileTypeID type, MusicSequenceFileFlags, SInt16 resolution, CFDataRef* out)
{
	if (!sequence || !out)
		return kAudio_ParamError;
	if (type != kMusicSequenceFile_MIDIType)
		return kAudioFileUnsupportedFileTypeError;
	Guard l(sequence->mutex);
	if (sequence->type == kMusicSequenceType_Samples)
		return kAudioToolboxErr_InvalidSequenceType;
	// beats need a number of ticks per beat, seconds a number of ticks per frame
	if (resolution && (resolution < 0) != (sequence->type == kMusicSequenceType_Seconds))
		return kAudio_ParamError;
	const std::vector<UInt8> bytes = writeMIDIFile(*sequence, resolution);
	*out = CFDataCreate(nullptr, bytes.data(), bytes.size());
	return noErr;
}

OSStatus MusicSequenceFileCreate(MusicSequence sequence, CFURLRef url, MusicSequenceFileTypeID type, MusicSequenceFileFlags flags, SInt16 resolution)
{
	if (!url)
		return kAudio_ParamError;
	CFDataRef data;
	OSStatus status = MusicSequenceFileCreateData(sequence, type, flags, resolution, &data);
	if (status != noErr)
		return status;
	char path[4096];
	status = kAudio_ParamError;
	if (CFURLGetFileSystemRepresentation(url, true, (UInt8*) path, sizeof(path)))
	{
		// without the flag a file that exists is left alone
		FILE* file = fopen(path, flags & kMusicSequenceFileFlags_EraseFile ? "wb" : "wbx");
		status = kAudioFilePermissionsError;
		if (file)
		{
			const size_t size = CFDataGetLength(data);
			const bool written = fwrite(CFDataGetBytePtr(data), 1, size, file) == size;
			status = fclose(file) == 0 && written ? OSStatus(noErr) : OSStatus(kAudioFileUnspecifiedError);
		}
	}
	CFRelease(data);
	return status;
}

static void addText(CFMutableDictionaryRef info, const char* key, const MIDIMetaEvent& meta)
{
	CFStringRef name = CFStringCreateWithCString(nullptr, key, kCFStringEncodingUTF8);
	CFStringRef text = CFStringCreateWithBytes(nullptr, meta.data, meta.dataLength, kCFStringEncodingUTF8, false);
	if (!text)
		text = CFStringCreateWithBytes(nullptr, meta.data, meta.dataLength, kCFStringEncodingISOLatin1, false);
	if (text)
	{
		CFDictionaryAddValue(info, name, text);
		CFRelease(text);
	}
	CFRelease(name);
}

static void addNumber(CFMutableDictionaryRef info, const char* key, Float64 value)
{
	CFStringRef name = CFStringCreateWithCString(nullptr, key, kCFStringEncodingUTF8);
	CFNumberRef number = CFNumberCreate(nullptr, kCFNumberDoubleType, &value);
	CFDictionaryAddValue(info, name, number);
	CFRelease(number);
	CFRelease(name);
}

CFDictionaryRef MusicSequenceGetInfoDictionary(MusicSequence sequence)
{
	CFMutableDictionaryRef info = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	if (!sequence)
		return info;
	Guard l(sequence->mutex);
	addNumber(info, kAFInfoDictionary_ApproximateDurationInSeconds, sequence->secondsForBeats(sequence->length()));
	for (const MusicEvent& e : sequence->tempo.events)
	{
		if (e.type == kMusicEventType_ExtendedTempo)
			addNumber(info, kAFInfoDictionary_Tempo, e.as<ExtendedTempoEvent>().bpm);
		else if (e.type == kMusicEventType_Meta)
		{
			const MIDIMetaEvent& meta = e.as<MIDIMetaEvent>();
			if (meta.metaEventType == 1)
				addText(info, kAFInfoDictionary_Comments, meta);
			else if (meta.metaEventType == 2)
				addText(info, kAFInfoDictionary_Copyright, meta);
			else if (meta.metaEventType == 3)
				addText(info, kAFInfoDictionary_Title, meta);
		}
	}
	return info;
}

// MARK: The API of tracks

#define ENTER_TRACK(track, valid) \
	if (!(track) || !(valid)) \
		return kAudio_ParamError; \
	Guard lock((track)->sequence->mutex)

OSStatus MusicTrackGetSequence(MusicTrack track, MusicSequence* out)
{
	if (!track || !out)
		return kAudio_ParamError;
	*out = track->sequence;
	return noErr;
}

OSStatus MusicTrackSetDestNode(MusicTrack track, AUNode node)
{
	ENTER_TRACK(track, true);
	if (track->isTempo || !track->sequence->graph)
		return kAudioToolboxErr_IllegalTrackDestination;
	OSStatus status = AUGraphNodeInfo(track->sequence->graph, node, nullptr, nullptr);
	if (status != noErr)
		return status;
	track->sequence->structure++;
	track->node = node;
	track->endpoint = 0;
	return noErr;
}

OSStatus MusicTrackSetDestMIDIEndpoint(MusicTrack track, MIDIEndpointRef endpoint)
{
	ENTER_TRACK(track, true);
	if (track->isTempo)
		return kAudioToolboxErr_IllegalTrackDestination;
	track->sequence->structure++;
	track->endpoint = endpoint;
	track->node = 0;
	return noErr;
}

OSStatus MusicTrackGetDestNode(MusicTrack track, AUNode* out)
{
	ENTER_TRACK(track, out);
	if (!track->node)
		return kAudioToolboxErr_IllegalTrackDestination;
	*out = track->node;
	return noErr;
}

OSStatus MusicTrackGetDestMIDIEndpoint(MusicTrack track, MIDIEndpointRef* out)
{
	ENTER_TRACK(track, out);
	if (!track->endpoint)
		return kAudioToolboxErr_IllegalTrackDestination;
	*out = track->endpoint;
	return noErr;
}

static UInt32 propertySize(UInt32 id)
{
	switch (id)
	{
		case kSequenceTrackProperty_LoopInfo: return sizeof(MusicTrackLoopInfo);
		case kSequenceTrackProperty_OffsetTime:
		case kSequenceTrackProperty_TrackLength: return sizeof(MusicTimeStamp);
		case kSequenceTrackProperty_MuteStatus:
		case kSequenceTrackProperty_SoloStatus: return sizeof(Boolean);
		case kSequenceTrackProperty_AutomatedParameters: return sizeof(UInt32);
		case kSequenceTrackProperty_TimeResolution: return sizeof(SInt16);
	}
	return 0;
}

OSStatus MusicTrackSetProperty(MusicTrack track, UInt32 id, void* data, UInt32 length)
{
	ENTER_TRACK(track, data);
	if (!propertySize(id) || length < propertySize(id))
		return kAudio_ParamError;
	if (track->isTempo && id != kSequenceTrackProperty_TrackLength)
		return kAudioToolboxErr_InvalidEventType;
	switch (id)
	{
		case kSequenceTrackProperty_LoopInfo:
		{
			const MusicTrackLoopInfo loop = *static_cast<const MusicTrackLoopInfo*>(data);
			if (!(loop.loopDuration >= 0) || loop.numberOfLoops < 0)
				return kAudio_ParamError;
			track->loop = loop;
			break;
		}
		case kSequenceTrackProperty_OffsetTime:
			track->offset = *static_cast<const MusicTimeStamp*>(data);
			break;
		case kSequenceTrackProperty_MuteStatus:
			track->mute = *static_cast<const Boolean*>(data) != 0;
			break;
		case kSequenceTrackProperty_SoloStatus:
			track->solo = *static_cast<const Boolean*>(data) != 0;
			break;
		case kSequenceTrackProperty_AutomatedParameters:
			// such a track has points of parameters, and nothing else
			if (*static_cast<const UInt32*>(data) && std::any_of(track->events.begin(), track->events.end(), [](const MusicEvent& e) { return e.type != kMusicEventType_Parameter; }))
				return kAudioToolboxErr_InvalidEventType;
			track->automated = *static_cast<const UInt32*>(data);
			break;
		case kSequenceTrackProperty_TrackLength:
			if (!(*static_cast<const MusicTimeStamp*>(data) >= 0))
				return kAudio_ParamError;
			track->fixedLength = *static_cast<const MusicTimeStamp*>(data);
			break;
		default:
			return kAudio_ParamError;
	}
	track->generation++;
	return noErr;
}

OSStatus MusicTrackGetProperty(MusicTrack track, UInt32 id, void* data, UInt32* ioLength)
{
	ENTER_TRACK(track, ioLength);
	const UInt32 size = propertySize(id);
	if (!size || (id == kSequenceTrackProperty_TimeResolution && !track->isTempo))
		return kAudio_ParamError;
	if (!data)
	{
		*ioLength = size;
		return noErr;
	}
	if (*ioLength < size)
		return kAudio_ParamError;
	*ioLength = size;
	const MusicTimeStamp length = track->length();
	switch (id)
	{
		case kSequenceTrackProperty_LoopInfo: memcpy(data, &track->loop, size); break;
		case kSequenceTrackProperty_OffsetTime: memcpy(data, &track->offset, size); break;
		case kSequenceTrackProperty_MuteStatus: memcpy(data, &track->mute, size); break;
		case kSequenceTrackProperty_SoloStatus: memcpy(data, &track->solo, size); break;
		case kSequenceTrackProperty_AutomatedParameters: memcpy(data, &track->automated, size); break;
		case kSequenceTrackProperty_TrackLength: memcpy(data, &length, size); break;
		case kSequenceTrackProperty_TimeResolution: memcpy(data, &track->sequence->resolution, size); break;
	}
	return noErr;
}

static bool validRange(MusicTimeStamp start, MusicTimeStamp end) { return start >= 0 && end >= start; }

// Moves the events of a range by `delta`; those that stay keep their order
static OSStatus shift(OpaqueMusicTrack& track, MusicTimeStamp start, MusicTimeStamp end, MusicTimeStamp delta)
{
	std::list<MusicEvent> moved;
	const auto first = track.firstAt(start), last = track.firstAt(end);
	if (first == last || delta == 0)
		return noErr;
	if (first->time + delta < 0)
		return kAudio_ParamError;
	moved.splice(moved.begin(), track.events, first, last);
	track.generation++;
	for (MusicEvent& e : moved)
		e.time += delta;
	// iterators stay with their events, as merging only relinks them
	track.events.merge(moved, [](const MusicEvent& a, const MusicEvent& b) { return a.time < b.time; });
	return noErr;
}

OSStatus MusicTrackMoveEvents(MusicTrack track, MusicTimeStamp start, MusicTimeStamp end, MusicTimeStamp delta)
{
	ENTER_TRACK(track, validRange(start, end) && std::isfinite(delta));
	return shift(*track, start, end, delta);
}

OSStatus MusicTrackClear(MusicTrack track, MusicTimeStamp start, MusicTimeStamp end)
{
	ENTER_TRACK(track, validRange(start, end));
	for (auto e = track->firstAt(start); e != track->events.end() && e->time < end;)
		e = track->erase(e);
	return noErr;
}

OSStatus MusicTrackCut(MusicTrack track, MusicTimeStamp start, MusicTimeStamp end)
{
	ENTER_TRACK(track, validRange(start, end));
	OSStatus status = MusicTrackClear(track, start, end);
	return status == noErr ? shift(*track, end, INFINITY, start - end) : status;
}

static bool accepts(const OpaqueMusicTrack& track, MusicEventType type)
{
	if (track.isTempo)
		return type == kMusicEventType_Meta || type == kMusicEventType_User || (type == kMusicEventType_ExtendedTempo && track.sequence->type == kMusicSequenceType_Beats);
	return type != kMusicEventType_ExtendedTempo && (!track.automated || type == kMusicEventType_Parameter);
}

static OSStatus copyEvents(MusicTrack source, MusicTimeStamp start, MusicTimeStamp end, MusicTrack dest, MusicTimeStamp at, bool makeRoom)
{
	if (!source || !dest || !validRange(start, end) || !(at >= 0))
		return kAudio_ParamError;
	std::unique_lock<std::recursive_mutex> l1(source->sequence->mutex, std::defer_lock), l2(dest->sequence->mutex, std::defer_lock);
	if (source->sequence == dest->sequence)
		l1.lock();
	else
		std::lock(l1, l2);
	std::vector<MusicEvent> copies;
	for (auto e = source->firstAt(start); e != source->events.end() && e->time < end; ++e)
	{
		if (!accepts(*dest, e->type))
			return kAudioToolboxErr_InvalidEventType;
		copies.push_back(*e);
		copies.back().time += at - start;
	}
	if (makeRoom)
		shift(*dest, at, INFINITY, std::min(end, std::max(start, source->length())) - start);
	for (MusicEvent& e : copies)
		dest->insert(MusicEvent(e));
	return noErr;
}

OSStatus MusicTrackCopyInsert(MusicTrack source, MusicTimeStamp start, MusicTimeStamp end, MusicTrack dest, MusicTimeStamp at)
{
	return copyEvents(source, start, end, dest, at, true);
}

OSStatus MusicTrackMerge(MusicTrack source, MusicTimeStamp start, MusicTimeStamp end, MusicTrack dest, MusicTimeStamp at)
{
	return copyEvents(source, start, end, dest, at, false);
}

static OSStatus newEvent(MusicTrack track, MusicTimeStamp time, MusicEventType type, const void* data)
{
	ENTER_TRACK(track, data && time >= 0 && time < kMusicTimeStamp_EndOfTrack && MusicEvent::size(type, data));
	if (!accepts(*track, type))
		return kAudioToolboxErr_InvalidEventType;
	track->insert(MusicEvent(time, type, data));
	return noErr;
}

OSStatus MusicTrackNewMIDINoteEvent(MusicTrack track, MusicTimeStamp time, const MIDINoteMessage* data) { return newEvent(track, time, kMusicEventType_MIDINoteMessage, data); }
OSStatus MusicTrackNewMIDIChannelEvent(MusicTrack track, MusicTimeStamp time, const MIDIChannelMessage* data) { return newEvent(track, time, kMusicEventType_MIDIChannelMessage, data); }
OSStatus MusicTrackNewMIDIRawDataEvent(MusicTrack track, MusicTimeStamp time, const MIDIRawData* data) { return newEvent(track, time, kMusicEventType_MIDIRawData, data); }
OSStatus MusicTrackNewExtendedNoteEvent(MusicTrack track, MusicTimeStamp time, const ExtendedNoteOnEvent* data) { return newEvent(track, time, kMusicEventType_ExtendedNote, data); }
OSStatus MusicTrackNewParameterEvent(MusicTrack track, MusicTimeStamp time, const ParameterEvent* data) { return newEvent(track, time, kMusicEventType_Parameter, data); }
OSStatus MusicTrackNewMetaEvent(MusicTrack track, MusicTimeStamp time, const MIDIMetaEvent* data) { return newEvent(track, time, kMusicEventType_Meta, data); }
OSStatus MusicTrackNewUserEvent(MusicTrack track, MusicTimeStamp time, const MusicEventUserData* data) { return newEvent(track, time, kMusicEventType_User, data); }
OSStatus MusicTrackNewAUPresetEvent(MusicTrack track, MusicTimeStamp time, const AUPresetEvent* data) { return newEvent(track, time, kMusicEventType_AUPreset, data); }
OSStatus MusicTrackNewExtendedTempoEvent(MusicTrack track, MusicTimeStamp time, Float64 bpm)
{
	const ExtendedTempoEvent e = { bpm };
	return newEvent(track, time, kMusicEventType_ExtendedTempo, &e);
}

// MARK: Iterators

#define ENTER_ITERATOR(iterator, valid) \
	if (!(iterator) || !(iterator)->track || !(valid)) \
		return kAudio_ParamError; \
	Guard lock((iterator)->track->sequence->mutex); \
	std::list<MusicEvent>& events = (iterator)->track->events

OSStatus NewMusicEventIterator(MusicTrack track, MusicEventIterator* out)
{
	ENTER_TRACK(track, out);
	*out = new OpaqueMusicEventIterator { track, track->events.begin() };
	track->iterators.push_back(*out);
	return noErr;
}

OSStatus DisposeMusicEventIterator(MusicEventIterator iterator)
{
	if (!iterator)
		return kAudio_ParamError;
	if (MusicTrack track = iterator->track)
	{
		Guard l(track->sequence->mutex);
		track->iterators.erase(std::find(track->iterators.begin(), track->iterators.end(), iterator));
	}
	delete iterator;
	return noErr;
}

OSStatus MusicEventIteratorSeek(MusicEventIterator iterator, MusicTimeStamp time)
{
	ENTER_ITERATOR(iterator, time >= 0);
	iterator->at = time >= kMusicTimeStamp_EndOfTrack ? events.end() : iterator->track->firstAt(time);
	return noErr;
}

OSStatus MusicEventIteratorNextEvent(MusicEventIterator iterator)
{
	ENTER_ITERATOR(iterator, true);
	if (iterator->at == events.end())
		return kAudioToolboxErr_EndOfTrack;
	++iterator->at;
	return noErr;
}

OSStatus MusicEventIteratorPreviousEvent(MusicEventIterator iterator)
{
	ENTER_ITERATOR(iterator, true);
	if (iterator->at == events.begin())
		return kAudioToolboxErr_StartOfTrack;
	--iterator->at;
	return noErr;
}

OSStatus MusicEventIteratorGetEventInfo(MusicEventIterator iterator, MusicTimeStamp* outTime, MusicEventType* outType, const void** outData, UInt32* outSize)
{
	ENTER_ITERATOR(iterator, true);
	if (iterator->at == events.end())
		return kAudioToolboxErr_EndOfTrack;
	if (outTime)
		*outTime = iterator->at->time;
	if (outType)
		*outType = iterator->at->type;
	if (outData)
		*outData = iterator->at->data.data();
	if (outSize)
		*outSize = iterator->at->data.size();
	return noErr;
}

OSStatus MusicEventIteratorSetEventInfo(MusicEventIterator iterator, MusicEventType type, const void* data)
{
	ENTER_ITERATOR(iterator, data);
	if (iterator->at == events.end())
		return kAudioToolboxErr_EndOfTrack;
	if (type == kMusicEventType_NULL || type == 2 || type > kMusicEventType_AUPreset || !accepts(*iterator->track, type))
		return kAudioToolboxErr_InvalidEventType;
	if (!MusicEvent::size(type, data))
		return kAudio_ParamError;
	MusicEvent changed(iterator->at->time, type, data);
	// what was there is let go with the temporary
	std::swap(iterator->at->type, changed.type);
	iterator->at->data.swap(changed.data);
	iterator->track->generation++;
	return noErr;
}

OSStatus MusicEventIteratorSetEventTime(MusicEventIterator iterator, MusicTimeStamp time)
{
	ENTER_ITERATOR(iterator, time >= 0 && time < kMusicTimeStamp_EndOfTrack);
	if (iterator->at == events.end())
		return kAudioToolboxErr_EndOfTrack;
	std::list<MusicEvent> moved;
	moved.splice(moved.begin(), events, iterator->at);
	moved.front().time = time;
	events.merge(moved, [](const MusicEvent& a, const MusicEvent& b) { return a.time < b.time; });
	iterator->track->generation++;
	return noErr;
}

OSStatus MusicEventIteratorDeleteEvent(MusicEventIterator iterator)
{
	ENTER_ITERATOR(iterator, true);
	if (iterator->at == events.end())
		return kAudioToolboxErr_EndOfTrack;
	iterator->track->erase(iterator->at);
	return noErr;
}

OSStatus MusicEventIteratorHasPreviousEvent(MusicEventIterator iterator, Boolean* out)
{
	ENTER_ITERATOR(iterator, out);
	*out = iterator->at != events.begin();
	return noErr;
}

OSStatus MusicEventIteratorHasNextEvent(MusicEventIterator iterator, Boolean* out)
{
	ENTER_ITERATOR(iterator, out);
	*out = iterator->at != events.end() && std::next(iterator->at) != events.end();
	return noErr;
}

OSStatus MusicEventIteratorHasCurrentEvent(MusicEventIterator iterator, Boolean* out)
{
	ENTER_ITERATOR(iterator, out);
	*out = iterator->at != events.end();
	return noErr;
}

// MARK: Showing

static void showTrack(const OpaqueMusicTrack& track, FILE* out)
{
	static const char* const names[] = { "null", "extended note", "?", "tempo", "user", "meta", "MIDI note", "MIDI channel", "MIDI raw data", "parameter", "AU preset" };
	fprintf(out, "  %s %p: %zu events, length %g\n", track.isTempo ? "tempo track" : "track", &track, track.events.size(), track.length());
	for (const MusicEvent& e : track.events)
	{
		fprintf(out, "    %10.4f %s", e.time, names[e.type]);
		if (e.type == kMusicEventType_MIDINoteMessage)
		{
			const MIDINoteMessage& m = e.as<MIDINoteMessage>();
			fprintf(out, " ch:%d note:%d vel:%d/%d dur:%g", m.channel, m.note, m.velocity, m.releaseVelocity, m.duration);
		}
		else if (e.type == kMusicEventType_MIDIChannelMessage)
			fprintf(out, " %02X %02X %02X", e.as<MIDIChannelMessage>().status, e.as<MIDIChannelMessage>().data1, e.as<MIDIChannelMessage>().data2);
		else if (e.type == kMusicEventType_ExtendedTempo)
			fprintf(out, " %g bpm", e.as<ExtendedTempoEvent>().bpm);
		else if (e.type == kMusicEventType_Meta)
			fprintf(out, " type %02X, %u bytes", e.as<MIDIMetaEvent>().metaEventType, unsigned(e.as<MIDIMetaEvent>().dataLength));
		fputc('\n', out);
	}
}

bool showSequence(void* object, FILE* out)
{
	if (showPlayer(object, out))
		return true;
	std::lock_guard<std::mutex> l(g_sequencesMutex);
	for (void* p : g_sequences)
	{
		OpaqueMusicSequence* s = static_cast<OpaqueMusicSequence*>(p);
		Guard l2(s->mutex);
		if (object == s)
		{
			fprintf(out, "MusicSequence %p: %zu tracks, graph %p\n", object, s->tracks.size(), s->graph);
			showTrack(s->tempo, out);
			for (const auto& t : s->tracks)
				showTrack(*t, out);
			return true;
		}
		if (object == &s->tempo)
		{
			showTrack(s->tempo, out);
			return true;
		}
		for (const auto& t : s->tracks)
			if (object == t.get())
			{
				showTrack(*t, out);
				return true;
			}
	}
	return false;
}
