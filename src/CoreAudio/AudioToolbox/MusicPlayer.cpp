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
#include <AudioToolbox/AudioComponent.h>
#include <CoreAudio/HostTime.h>
#include <algorithm>
#include <cmath>
#include <dlfcn.h>
#include <set>
#include <shared_mutex>
#include <thread>
#include <unistd.h>

// A player follows the render cycles of its sequence's graph: before each one it hands the
// destinations what belongs to it, with the offsets in the slice. When there are only MIDI
// destinations and no graph, a thread stays a little ahead of the clock instead.

namespace {

// CoreMIDI is only needed by those who play to a MIDI endpoint
struct MIDI
{
	decltype(&MIDIClientCreate) clientCreate;
	decltype(&MIDIOutputPortCreate) portCreate;
	decltype(&MIDISend) send;
	decltype(&MIDIFlushOutput) flush;
	MIDIPortRef port = 0;

	static MIDI* shared()
	{
		static MIDI* midi = [] () -> MIDI* {
			void* lib = dlopen("/System/Library/Frameworks/CoreMIDI.framework/Versions/A/CoreMIDI", RTLD_LAZY);
			MIDI* m = new MIDI;
			MIDIClientRef client;
			if (lib && (m->clientCreate = (decltype(clientCreate)) dlsym(lib, "MIDIClientCreate")) && (m->portCreate = (decltype(portCreate)) dlsym(lib, "MIDIOutputPortCreate"))
				&& (m->send = (decltype(send)) dlsym(lib, "MIDISend")) && (m->flush = (decltype(flush)) dlsym(lib, "MIDIFlushOutput"))
				&& m->clientCreate(CFSTR("MusicPlayer"), nullptr, nullptr, &client) == noErr && m->portCreate(client, CFSTR("MusicPlayer"), &m->port) == noErr)
				return m;
			delete m;
			return nullptr;
		}();
		return midi;
	}
	void message(MIDIEndpointRef destination, UInt64 time, const UInt8* data, size_t size)
	{
		// a packet takes up to 64 KiB, but only this much is on the stack
		alignas(MIDIPacketList) UInt8 buffer[1024 + sizeof(MIDIPacketList)];
		MIDIPacketList* list = reinterpret_cast<MIDIPacketList*>(buffer);
		while (size)
		{
			const size_t part = std::min<size_t>(size, 1024);
			list->numPackets = 1;
			list->packet[0].timeStamp = time;
			list->packet[0].length = part;
			memcpy(list->packet[0].data, data, part);
			send(port, destination, list);
			data += part;
			size -= part;
		}
	}
};

struct Destination
{
	AudioUnit unit = nullptr;
	MIDIEndpointRef endpoint = 0;

	void midi(UInt32 frame, UInt64 host, UInt8 status, UInt8 data1, UInt8 data2) const
	{
		if (unit)
			MusicDeviceMIDIEvent(unit, status, data1, data2, frame);
		else if (endpoint)
		{
			const UInt8 bytes[3] = { status, data1, data2 };
			MIDI::shared()->message(endpoint, host, bytes, (status & 0xe0) == 0xc0 ? 2 : 3);
		}
	}
	void raw(UInt32 frame, UInt64 host, const MIDIRawData& message) const
	{
		if (endpoint)
			MIDI::shared()->message(endpoint, host, message.data, message.length);
		else if (unit && message.length && message.data[0] == 0xf0)
			MusicDeviceSysEx(unit, message.data, message.length);
		else if (unit && message.length && message.data[0] & 0x80)
			MusicDeviceMIDIEvent(unit, message.data[0], message.length > 1 ? message.data[1] : 0, message.length > 2 ? message.data[2] : 0, frame);
	}
};

struct Sounding
{
	MusicTimeStamp end;
	Destination to;
	bool extended;
	UInt8 channel, note, releaseVelocity;
	MusicDeviceGroupID group;
	NoteInstanceID instance;
};

struct TrackState
{
	OpaqueMusicTrack* track;
	Destination to;
	UInt32 generation;
	std::list<MusicEvent>::iterator near;	// where the last slice ended
	MusicTimeStamp length;					// at that generation
};

struct Due
{
	MusicTimeStamp time;	// in the player's beats
	const MusicEvent* event;
	const TrackState* state;
};

// One render cycle, or one step of the clock
struct Slice
{
	MusicTimeStamp from, to;	// the events that fall on its frames, rounded
	MusicTimeStamp end;			// where the next one starts
	Float64 fromSeconds, rate;	// frames per second of the sequence, 0 without a graph
	UInt32 frames;
	UInt64 host;				// at `from`, 0 when unknown
	Float64 scalar;
};

std::shared_mutex g_mutex;		// held shared while a player renders
std::set<OpaqueMusicPlayer*> g_players;
thread_local OpaqueMusicPlayer* t_rendering;

} // namespace

struct OpaqueMusicPlayer
{
	OSStatus preroll();
	OSStatus start();
	OSStatus stop();
	void setTime(MusicTimeStamp beats);
	MusicTimeStamp time();
	// The clock goes on from here; in a graph the next slice does that
	void rebase(MusicTimeStamp beats)
	{
		if (m_graph)
			return;
		m_host = AudioGetCurrentHostTime();
		m_hostBeats = beats;
	}
	bool reference(UInt64& host, Float64& seconds);

	std::recursive_mutex mutex;		// taken before the sequence's
	MusicSequence sequence = nullptr;
	Float64 scalar = 1;
	bool playing = false;
private:
	OSStatus prepareTracks();
	void advance(Slice& slice);
	void deliver(const Due& due, const Slice& slice);
	void deliverAutomation(const TrackState& state, const Slice& slice);
	void endNotes(MusicTimeStamp until, bool inclusive, const Slice* slice);
	void collect(TrackState& state, const Slice& slice);
	static UInt32 frameOf(Float64 seconds, const Slice& slice);
	static UInt64 hostOf(Float64 seconds, const Slice& slice);
	static OSStatus rendering(void* self, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* ts, UInt32 bus, UInt32 frames, AudioBufferList* data);
	void clock();

	MusicTimeStamp m_position = 0;	// where the next slice starts
	MusicTimeStamp m_done = 0;		// events before this have been delivered; up to half a frame less
	UInt32 m_epoch = 0;				// changes when the position is set
	UInt64 m_host = 0;				// a host time, and the position that goes with it
	MusicTimeStamp m_hostBeats = 0;
	AUGraph m_graph = nullptr;		// the one that is watched
	bool m_startedGraph = false;
	Float64 m_sampleRate = 0;
	UInt32 m_structure = 0;
	std::vector<TrackState> m_tracks;
	std::vector<Due> m_due;
	std::vector<Sounding> m_sounding;
	std::thread m_clock;
};

typedef std::lock_guard<std::recursive_mutex> Guard;

// MARK: The default graph

// A synthesizer, a dynamics processor and the default output
AUGraph makeDefaultGraph()
{
	AUGraph graph;
	NewAUGraph(&graph);
	AUNode synth, dynamics, output;
	const AudioComponentDescription descs[3] = {
		{ kAudioUnitType_MusicDevice, kAudioUnitSubType_DLSSynth, kAudioUnitManufacturer_Apple, 0, 0 },
		{ kAudioUnitType_Effect, kAudioUnitSubType_DynamicsProcessor, kAudioUnitManufacturer_Apple, 0, 0 },
		{ kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0 },
	};
	if (AUGraphOpen(graph) == noErr && AUGraphAddNode(graph, &descs[0], &synth) == noErr && AUGraphAddNode(graph, &descs[1], &dynamics) == noErr && AUGraphAddNode(graph, &descs[2], &output) == noErr
		&& AUGraphConnectNodeInput(graph, synth, 0, dynamics, 0) == noErr && AUGraphConnectNodeInput(graph, dynamics, 0, output, 0) == noErr)
		return graph;
	DisposeAUGraph(graph);
	return nullptr;
}

// MARK: Preparing

// Finds out where the tracks go
OSStatus OpaqueMusicPlayer::prepareTracks()
{
	OSStatus status = noErr;
	AudioUnit device = nullptr;
	UInt32 count = 0;
	if (sequence->graph && AUGraphGetNodeCount(sequence->graph, &count) != noErr)
		return kAudioToolboxErr_CannotDoInCurrentContext;
	for (UInt32 i = 0; i < count && !device; i++)
	{
		AUNode node;
		AudioComponentDescription desc;
		AudioUnit unit;
		if (AUGraphGetIndNode(sequence->graph, i, &node) == noErr && AUGraphNodeInfo(sequence->graph, node, &desc, &unit) == noErr && desc.componentType == kAudioUnitType_MusicDevice)
			device = unit;
	}
	m_tracks.clear();
	for (const auto& t : sequence->tracks)
	{
		TrackState state = { t.get(), {}, t->generation - 1, {}, 0 };
		if (t->endpoint)
		{
			if (MIDI::shared())
				state.to.endpoint = t->endpoint;
		}
		else if (!t->node)
			state.to.unit = device;
		else if (AUGraphNodeInfo(sequence->graph, t->node, nullptr, &state.to.unit) != noErr)
			state.to.unit = nullptr;
		if (!state.to.unit && !state.to.endpoint && std::any_of(t->events.begin(), t->events.end(), [](const MusicEvent& e) { return e.type != kMusicEventType_User && e.type != kMusicEventType_Meta; }))
			status = kAudioToolboxError_NoTrackDestination;
		m_tracks.push_back(state);
	}
	m_structure = sequence->structure;
	return status;
}

OSStatus OpaqueMusicPlayer::preroll()
{
	if (!sequence)
		return kAudioToolboxErr_NoSequence;
	Guard l(sequence->mutex);
	if (!sequence->graph && (sequence->tracks.empty() || std::any_of(sequence->tracks.begin(), sequence->tracks.end(), [](const std::unique_ptr<OpaqueMusicTrack>& t) { return !t->endpoint; })))
	{
		AUGraph graph;
		OSStatus status = MusicSequenceGetAUGraph(sequence, &graph);
		if (status != noErr)
			return status;
	}
	if (sequence->graph)
	{
		OSStatus status = AUGraphOpen(sequence->graph);
		if (status == noErr)
			status = AUGraphInitialize(sequence->graph);
		if (status != noErr)
			return status;
		m_sampleRate = graphRenderRate(sequence->graph);
	}
	m_due.reserve(1024);
	m_sounding.reserve(256);
	return prepareTracks();
}

// MARK: Control

OSStatus OpaqueMusicPlayer::start()
{
	if (playing)
		return kAudioToolboxErr_InvalidPlayerState;
	OSStatus status = preroll();
	if (status != noErr)
		return status;
	m_host = 0;
	m_epoch++;
	playing = true;
	m_graph = sequence->graph;
	if (!m_graph)
	{
		m_host = AudioGetCurrentHostTime();
		m_hostBeats = m_position;
		m_clock = std::thread(&OpaqueMusicPlayer::clock, this);
		return noErr;
	}
	Boolean running = false;
	status = AUGraphAddRenderNotify(m_graph, rendering, this);
	if (status == noErr)
	{
		AUGraphIsRunning(m_graph, &running);
		m_startedGraph = !running;
		if (!running)
			status = AUGraphStart(m_graph);
		if (status != noErr)
			AUGraphRemoveRenderNotify(m_graph, rendering, this);
	}
	if (status != noErr)
	{
		playing = false;
		m_graph = nullptr;
	}
	return status;
}

OSStatus OpaqueMusicPlayer::stop()
{
	if (!playing)
		return noErr;
	m_position = m_done = time();
	playing = false;
	m_epoch++;
	endNotes(INFINITY, true, nullptr);
	if (m_graph)
	{
		AUGraphRemoveRenderNotify(m_graph, rendering, this);
		if (m_startedGraph)
			AUGraphStop(m_graph);
		m_graph = nullptr;
	}
	if (m_clock.joinable())
	{
		if (m_clock.get_id() == std::this_thread::get_id())
			m_clock.detach();
		else
		{
			// it may be waiting for the mutex to see that it is over
			std::thread clock;
			clock.swap(m_clock);
			mutex.unlock();
			clock.join();
			mutex.lock();
		}
	}
	return noErr;
}

void OpaqueMusicPlayer::setTime(MusicTimeStamp beats)
{
	if (playing)
		endNotes(INFINITY, true, nullptr);
	m_position = m_done = beats;
	m_epoch++;
	m_host = 0;
	if (playing)
		rebase(beats);
}

MusicTimeStamp OpaqueMusicPlayer::time()
{
	if (!playing || !m_host || !sequence)
		return m_position;
	Guard l(sequence->mutex);
	const UInt64 now = AudioGetCurrentHostTime();
	const Float64 passed = now > m_host ? AudioConvertHostTimeToNanos(now - m_host) * 1e-9 * scalar : 0;
	// not further than what has been played
	return std::min(m_position, sequence->beatsForSeconds(sequence->secondsForBeats(m_hostBeats) + passed));
}

// A host time and the seconds of the sequence that go with it
bool OpaqueMusicPlayer::reference(UInt64& host, Float64& seconds)
{
	if (!playing || !m_host)
		return false;
	host = m_host;
	seconds = sequence->secondsForBeats(m_hostBeats);
	return true;
}

// MARK: Playing

UInt32 OpaqueMusicPlayer::frameOf(Float64 seconds, const Slice& slice)
{
	if (!slice.frames)
		return 0;
	const Float64 frame = std::floor((seconds - slice.fromSeconds) * slice.rate + 0.5);
	return UInt32(std::max(0.0, std::min(slice.frames - 1.0, frame)));
}

UInt64 OpaqueMusicPlayer::hostOf(Float64 seconds, const Slice& slice)
{
	return slice.host ? slice.host + AudioConvertNanosToHostTime(UInt64(std::max(0.0, (seconds - slice.fromSeconds) / slice.scalar) * 1e9)) : 0;
}

// Ends the notes that are over by `until`, in the order of their ends
void OpaqueMusicPlayer::endNotes(MusicTimeStamp until, bool inclusive, const Slice* slice)
{
	for (;;)
	{
		auto next = std::min_element(m_sounding.begin(), m_sounding.end(), [](const Sounding& a, const Sounding& b) { return a.end < b.end; });
		if (next == m_sounding.end() || !(next->end < until || (inclusive && next->end <= until)))
			return;
		const Sounding s = *next;
		m_sounding.erase(next);
		UInt32 frame = 0;
		UInt64 host = 0;
		if (slice)
		{
			const Float64 seconds = sequence->secondsForBeats(s.end);
			frame = frameOf(seconds, *slice);
			host = hostOf(seconds, *slice);
		}
		if (s.extended)
			MusicDeviceStopNote(s.to.unit, s.group, s.instance, frame);
		else
			s.to.midi(frame, host, 0x80 | s.channel, s.note, s.releaseVelocity);
	}
}

// Adds the events of a track that are due, whose end is repeated when it loops
void OpaqueMusicPlayer::collect(TrackState& state, const Slice& slice)
{
	OpaqueMusicTrack& track = *state.track;
	if (state.generation != track.generation)
	{
		state.generation = track.generation;
		state.near = track.events.begin();
		state.length = track.length();
	}
	const MusicTimeStamp from = slice.from - track.offset, to = slice.to - track.offset;
	const bool loops = track.loop.loopDuration > 0 && track.loop.loopDuration <= state.length && track.loop.numberOfLoops != 1;
	// what is at the very end is still played, unless that is where the loop starts again
	const MusicTimeStamp end = loops ? state.length : track.fixedLength >= 0 ? std::nextafter(state.length, INFINITY) : INFINITY;

	auto range = [&](MusicTimeStamp a, MusicTimeStamp b, MusicTimeStamp shift) {
		auto& at = state.near;
		while (at != track.events.begin() && std::prev(at)->time >= a)
			--at;
		while (at != track.events.end() && at->time < a)
			++at;
		for (; at != track.events.end() && at->time < b; ++at)
			m_due.push_back({ at->time + shift + track.offset, &*at, &state });
	};
	if (from < end)
		range(from, std::min(to, end), 0);
	if (!loops || to <= end)
		return;
	const MusicTimeStamp length = track.loop.loopDuration;
	for (SInt64 round = std::max(SInt64(0), SInt64(std::floor((from - end) / length))); end + round * length < to; round++)
	{
		if (track.loop.numberOfLoops && round + 1 >= track.loop.numberOfLoops)
			break;
		const MusicTimeStamp shift = (round + 1) * length;
		range(std::max(from - shift, end - length), std::min(to - shift, end), shift);
	}
}

void OpaqueMusicPlayer::deliver(const Due& due, const Slice& slice)
{
	const MusicEvent& e = *due.event;
	const Destination& to = due.state->to;
	const Float64 seconds = sequence->secondsForBeats(due.time);
	const UInt32 frame = frameOf(seconds, slice);
	const UInt64 host = hostOf(seconds, slice);
	switch (e.type)
	{
		case kMusicEventType_MIDINoteMessage:
		{
			const MIDINoteMessage& n = e.as<MIDINoteMessage>();
			if (!to.unit && !to.endpoint)
				break;
			to.midi(frame, host, 0x90 | n.channel, n.note, n.velocity);
			m_sounding.push_back({ due.time + n.duration, to, false, n.channel, n.note, n.releaseVelocity, 0, 0 });
			break;
		}
		case kMusicEventType_ExtendedNote:
		{
			const ExtendedNoteOnEvent& n = e.as<ExtendedNoteOnEvent>();
			NoteInstanceID instance;
			if (to.unit && MusicDeviceStartNote(to.unit, n.instrumentID, n.groupID, &instance, frame, &n.extendedParams) == noErr)
				m_sounding.push_back({ due.time + n.duration, to, true, 0, 0, 0, n.groupID, instance });
			break;
		}
		case kMusicEventType_MIDIChannelMessage:
			to.midi(frame, host, e.as<MIDIChannelMessage>().status, e.as<MIDIChannelMessage>().data1, e.as<MIDIChannelMessage>().data2);
			break;
		case kMusicEventType_MIDIRawData:
			to.raw(frame, host, e.as<MIDIRawData>());
			break;
		case kMusicEventType_Parameter:
			if (to.unit)
				AudioUnitSetParameter(to.unit, e.as<ParameterEvent>().parameterID, e.as<ParameterEvent>().scope, e.as<ParameterEvent>().element, e.as<ParameterEvent>().value, frame);
			break;
		case kMusicEventType_AUPreset:
			if (to.unit)
				AudioUnitSetProperty(to.unit, kAudioUnitProperty_ClassInfo, e.as<AUPresetEvent>().scope, e.as<AUPresetEvent>().element, &e.as<AUPresetEvent>().preset, sizeof(CFPropertyListRef));
			break;
		case kMusicEventType_User:
			if (sequence->callback)
				sequence->callback(sequence->callbackData, sequence, due.state->track, due.time, &e.as<MusicEventUserData>(), slice.from, slice.to);
			break;
	}
}

// The points of an automated track are connected with ramps, scheduled anew for each slice
void OpaqueMusicPlayer::deliverAutomation(const TrackState& state, const Slice& slice)
{
	const std::list<MusicEvent>& events = state.track->events;
	const MusicTimeStamp offset = state.track->offset;
	if (!state.to.unit)
		return;
	for (auto a = events.begin(); a != events.end() && a->time + offset < slice.to; ++a)
	{
		const ParameterEvent& p = a->as<ParameterEvent>();
		auto b = std::find_if(std::next(a), events.end(), [&](const MusicEvent& e) {
			const ParameterEvent& q = e.as<ParameterEvent>();
			return q.parameterID == p.parameterID && q.scope == p.scope && q.element == p.element;
		});
		const Float64 start = sequence->secondsForBeats(a->time + offset);
		AudioUnitParameterEvent event = { p.scope, p.element, p.parameterID, kParameterEvent_Immediate };
		if (b == events.end())
		{
			if (a->time + offset < slice.from)
				continue;
			event.eventValues.immediate = { frameOf(start, slice), p.value };
		}
		else
		{
			if (b->time + offset <= slice.from)
				continue;
			const Float64 end = sequence->secondsForBeats(b->time + offset);
			event.eventType = kParameterEvent_Ramped;
			event.eventValues.ramp = { SInt32(std::lround((start - slice.fromSeconds) * slice.rate)), UInt32(std::max(1l, std::lround((end - start) * slice.rate))), p.value, b->as<ParameterEvent>().value };
		}
		if (AudioUnitScheduleParameters(state.to.unit, &event, 1) == noErr)
			continue;
		// for units that cannot, the value at the start of the slice
		Float32 value = p.value;
		if (b != events.end())
			value += (b->as<ParameterEvent>().value - p.value) * std::max(0.0, std::min(1.0, (slice.from - offset - a->time) / (b->time - a->time)));
		AudioUnitSetParameter(state.to.unit, p.parameterID, p.scope, p.element, value, 0);
	}
}

void OpaqueMusicPlayer::advance(Slice& slice)
{
	if (m_structure != sequence->structure)
		prepareTracks();
	const UInt32 epoch = m_epoch;
	m_due.clear();
	const bool solo = std::any_of(m_tracks.begin(), m_tracks.end(), [](const TrackState& t) { return t.track->solo; });
	for (TrackState& t : m_tracks)
	{
		if (t.track->mute || (solo && !t.track->solo))
			continue;
		if (t.track->automated && slice.rate)
			deliverAutomation(t, slice);
		else
			collect(t, slice);
	}
	std::stable_sort(m_due.begin(), m_due.end(), [](const Due& a, const Due& b) { return a.time < b.time; });
	const UInt32 structure = sequence->structure;
	for (size_t i = 0; i < m_due.size(); i++)
	{
		endNotes(m_due[i].time, true, &slice);
		deliver(m_due[i], slice);
		// a callback may have changed everything
		if (m_epoch != epoch || !sequence || sequence->structure != structure)
			break;
	}
	if (m_epoch != epoch || !sequence)
		return;
	endNotes(slice.to, false, &slice);
	m_position = slice.end;
	m_done = slice.to;
}

OSStatus OpaqueMusicPlayer::rendering(void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* ts, UInt32, UInt32 frames, AudioBufferList*)
{
	OpaqueMusicPlayer* self = static_cast<OpaqueMusicPlayer*>(user);
	if (!(*flags & kAudioUnitRenderAction_PreRender))
		return noErr;
	// Whoever holds one of these is about to change something; what is missed now belongs to
	// the next slice, as the position stays where it is.
	std::shared_lock<std::shared_mutex> all(g_mutex, std::try_to_lock);
	if (!all || !g_players.count(self))
		return noErr;
	std::unique_lock<std::recursive_mutex> l(self->mutex, std::try_to_lock);
	if (!l || !self->playing || !self->sequence || !(self->m_sampleRate > 0))
		return noErr;
	MusicSequence sequence = self->sequence;
	std::unique_lock<std::recursive_mutex> l2(sequence->mutex, std::try_to_lock);
	if (!l2)
		return noErr;
	Slice slice;
	slice.from = self->m_done;
	slice.fromSeconds = sequence->secondsForBeats(self->m_position);
	slice.scalar = self->scalar;
	slice.rate = self->m_sampleRate / self->scalar;
	slice.frames = frames;
	slice.to = sequence->beatsForSeconds(slice.fromSeconds + (frames - 0.5) / slice.rate);
	slice.end = sequence->beatsForSeconds(slice.fromSeconds + frames / slice.rate);
	slice.host = ts->mFlags & kAudioTimeStampHostTimeValid ? ts->mHostTime : 0;
	self->m_host = slice.host;
	self->m_hostBeats = self->m_position;
	t_rendering = self;
	self->advance(slice);
	t_rendering = nullptr;
	return noErr;
}

void OpaqueMusicPlayer::clock()
{
	const Float64 kAhead = 0.03;
	for (;;)
	{
		{
			Guard l(mutex);
			if (!playing || !sequence || m_graph)
				return;
			Guard l2(sequence->mutex);
			Slice slice = {};
			slice.from = m_done;
			slice.fromSeconds = sequence->secondsForBeats(slice.from);
			slice.scalar = scalar;
			const Float64 reference = sequence->secondsForBeats(m_hostBeats), now = AudioConvertHostTimeToNanos(AudioGetCurrentHostTime() - m_host) * 1e-9;
			slice.host = m_host + AudioConvertNanosToHostTime(UInt64(std::max(0.0, (slice.fromSeconds - reference) / scalar) * 1e9));
			slice.to = slice.end = sequence->beatsForSeconds(reference + (now + kAhead) * scalar);
			if (slice.to > slice.from)
			{
				t_rendering = this;
				advance(slice);
				t_rendering = nullptr;
				if (!playing)
					return;
			}
		}
		usleep(5000);
	}
}

// MARK: The API

void forgetSequence(OpaqueMusicSequence* sequence)
{
	std::vector<OpaqueMusicPlayer*> players;
	{
		std::shared_lock<std::shared_mutex> l(g_mutex);
		players.assign(g_players.begin(), g_players.end());
	}
	for (OpaqueMusicPlayer* p : players)
	{
		Guard l(p->mutex);
		if (p->sequence != sequence)
			continue;
		p->stop();
		p->sequence = nullptr;
	}
}

bool showPlayer(void* object, FILE* out)
{
	std::shared_lock<std::shared_mutex> l(g_mutex);
	OpaqueMusicPlayer* p = static_cast<OpaqueMusicPlayer*>(object);
	if (!g_players.count(p))
		return false;
	Guard l2(p->mutex);
	fprintf(out, "MusicPlayer %p: %s at %g, sequence %p\n", object, p->playing ? "playing" : "stopped", p->time(), p->sequence);
	return true;
}

OSStatus NewMusicPlayer(MusicPlayer* out)
{
	if (!out)
		return kAudio_ParamError;
	*out = new OpaqueMusicPlayer;
	std::unique_lock<std::shared_mutex> l(g_mutex);
	g_players.insert(*out);
	return noErr;
}

OSStatus DisposeMusicPlayer(MusicPlayer player)
{
	if (!player)
		return kAudio_ParamError;
	if (t_rendering)
		return kAudioToolboxErr_CannotDoInCurrentContext;
	{
		Guard l(player->mutex);
		player->stop();
	}
	{
		// no render cycle has it any more afterwards
		std::unique_lock<std::shared_mutex> l(g_mutex);
		g_players.erase(player);
	}
	delete player;
	return noErr;
}

OSStatus MusicPlayerSetSequence(MusicPlayer player, MusicSequence sequence)
{
	if (!player)
		return kAudio_ParamError;
	Guard l(player->mutex);
	if (player->playing)
		return kAudioToolboxErr_InvalidPlayerState;
	player->sequence = sequence;
	return noErr;
}

OSStatus MusicPlayerGetSequence(MusicPlayer player, MusicSequence* out)
{
	if (!player || !out)
		return kAudio_ParamError;
	Guard l(player->mutex);
	if (!player->sequence)
		return kAudioToolboxErr_NoSequence;
	*out = player->sequence;
	return noErr;
}

OSStatus MusicPlayerSetTime(MusicPlayer player, MusicTimeStamp time)
{
	if (!player || !(time >= 0) || std::isinf(time))
		return kAudio_ParamError;
	Guard l(player->mutex);
	if (!player->sequence)
		return kAudioToolboxErr_NoSequence;
	Guard l2(player->sequence->mutex);
	player->setTime(time);
	return noErr;
}

OSStatus MusicPlayerGetTime(MusicPlayer player, MusicTimeStamp* out)
{
	if (!player || !out)
		return kAudio_ParamError;
	Guard l(player->mutex);
	*out = player->time();
	return noErr;
}

OSStatus MusicPlayerGetHostTimeForBeats(MusicPlayer player, MusicTimeStamp beats, UInt64* out)
{
	if (!player || !out)
		return kAudio_ParamError;
	Guard l(player->mutex);
	if (!player->sequence)
		return kAudioToolboxErr_NoSequence;
	Guard l2(player->sequence->mutex);
	UInt64 host;
	Float64 seconds;
	if (!player->reference(host, seconds))
		return kAudioToolboxErr_InvalidPlayerState;
	const Float64 delta = (player->sequence->secondsForBeats(beats) - seconds) / player->scalar;
	const UInt64 ticks = AudioConvertNanosToHostTime(UInt64(std::fabs(delta) * 1e9));
	*out = delta >= 0 ? host + ticks : host > ticks ? host - ticks : 0;
	return noErr;
}

OSStatus MusicPlayerGetBeatsForHostTime(MusicPlayer player, UInt64 time, MusicTimeStamp* out)
{
	if (!player || !out)
		return kAudio_ParamError;
	Guard l(player->mutex);
	if (!player->sequence)
		return kAudioToolboxErr_NoSequence;
	Guard l2(player->sequence->mutex);
	UInt64 host;
	Float64 seconds;
	if (!player->reference(host, seconds))
		return kAudioToolboxErr_InvalidPlayerState;
	const Float64 delta = time >= host ? Float64(AudioConvertHostTimeToNanos(time - host)) : -Float64(AudioConvertHostTimeToNanos(host - time));
	*out = player->sequence->beatsForSeconds(seconds + delta * 1e-9 * player->scalar);
	return noErr;
}

OSStatus MusicPlayerPreroll(MusicPlayer player)
{
	if (!player)
		return kAudio_ParamError;
	Guard l(player->mutex);
	return player->preroll();
}

OSStatus MusicPlayerStart(MusicPlayer player)
{
	if (!player)
		return kAudio_ParamError;
	Guard l(player->mutex);
	return player->start();
}

OSStatus MusicPlayerStop(MusicPlayer player)
{
	if (!player)
		return kAudio_ParamError;
	Guard l(player->mutex);
	return player->stop();
}

OSStatus MusicPlayerIsPlaying(MusicPlayer player, Boolean* out)
{
	if (!player || !out)
		return kAudio_ParamError;
	Guard l(player->mutex);
	*out = player->playing;
	return noErr;
}

OSStatus MusicPlayerSetPlayRateScalar(MusicPlayer player, Float64 scalar)
{
	if (!player || !(scalar > 0) || std::isinf(scalar))
		return kAudio_ParamError;
	Guard l(player->mutex);
	if (player->playing && player->sequence)
	{
		// without a jump
		Guard l2(player->sequence->mutex);
		const MusicTimeStamp now = player->time();
		player->scalar = scalar;
		player->rebase(now);
	}
	player->scalar = scalar;
	return noErr;
}

OSStatus MusicPlayerGetPlayRateScalar(MusicPlayer player, Float64* out)
{
	if (!player || !out)
		return kAudio_ParamError;
	Guard l(player->mutex);
	*out = player->scalar;
	return noErr;
}
