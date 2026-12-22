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

// Standard MIDI Files, after "Standard MIDI Files 1.0" of the MIDI Manufacturers Association
#include "MusicSequence.h"
#include <AudioToolbox/AudioFile.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace {

// Reads never go past the end; `failed` says that one tried to
struct Reader
{
	const UInt8* at;
	const UInt8* end;
	bool failed = false;

	size_t left() const { return end - at; }
	UInt8 byte()
	{
		if (at < end)
			return *at++;
		failed = true;
		return 0;
	}
	UInt32 number(int bytes)
	{
		UInt32 v = 0;
		while (bytes--)
			v = v << 8 | byte();
		return v;
	}
	UInt32 variable()
	{
		UInt32 v = 0;
		for (int i = 0; i < 4; i++)
		{
			const UInt8 b = byte();
			v = v << 7 | (b & 0x7f);
			if (!(b & 0x80))
				return v;
		}
		failed = true;
		return 0;
	}
	const UInt8* take(size_t size)
	{
		if (size > left())
		{
			failed = true;
			return nullptr;
		}
		at += size;
		return at - size;
	}
};

struct FileTrack
{
	std::vector<MusicEvent> events;		// all but tempos
	std::vector<std::pair<MusicTimeStamp, Float64>> tempos;
	MusicTimeStamp end = 0;
};

int dataBytes(UInt8 status) { return (status & 0xf0) == 0xc0 || (status & 0xf0) == 0xd0 ? 1 : 2; }

bool readTrack(Reader in, Float64 beatsPerTick, FileTrack& track)
{
	std::map<UInt16, std::vector<size_t>> sounding;	// by channel and note, in the order they were started
	UInt64 ticks = 0;
	UInt8 running = 0;
	bool ended = false;
	std::vector<UInt8> raw;
	auto now = [&] { return ticks * beatsPerTick; };

	while (in.left() && !ended)
	{
		ticks += in.variable();
		UInt8 status = in.byte();
		if (in.failed)
			return false;
		if (status == 0xff)
		{
			const UInt8 type = in.byte();
			const UInt32 size = in.variable();
			const UInt8* data = in.take(size);
			if (in.failed)
				return false;
			running = 0;
			if (type == 0x2f)
				ended = true;
			else if (type == 0x51 && size == 3)
			{
				const UInt32 microseconds = data[0] << 16 | data[1] << 8 | data[2];
				if (microseconds)
					track.tempos.push_back({ now(), 60e6 / microseconds });
			}
			else
			{
				raw.assign(offsetof(MIDIMetaEvent, data) + size, 0);
				MIDIMetaEvent* meta = reinterpret_cast<MIDIMetaEvent*>(raw.data());
				meta->metaEventType = type;
				meta->dataLength = size;
				memcpy(meta->data, data, size);
				track.events.emplace_back(now(), kMusicEventType_Meta, meta);
			}
			continue;
		}
		if (status == 0xf0 || status == 0xf7)
		{
			const UInt32 size = in.variable();
			const UInt8* data = in.take(size);
			if (in.failed)
				return false;
			running = 0;
			// F0 is part of the message, F7 only introduces bytes
			const UInt32 length = size + (status == 0xf0);
			raw.assign(offsetof(MIDIRawData, data) + length, 0);
			MIDIRawData* message = reinterpret_cast<MIDIRawData*>(raw.data());
			message->length = length;
			UInt8* to = message->data;
			if (status == 0xf0)
				*to++ = 0xf0;
			memcpy(to, data, size);
			track.events.emplace_back(now(), kMusicEventType_MIDIRawData, message);
			continue;
		}
		UInt8 first;
		if (status & 0x80)
		{
			if (status > 0xf0)
				return false;
			running = status;
			first = in.byte();
		}
		else
		{
			if (!running)
				return false;
			first = status;
			status = running;
		}
		const UInt8 second = dataBytes(status) == 2 ? in.byte() : 0;
		if (in.failed || first > 127 || second > 127)
			return false;
		const UInt16 key = (status & 0xf) << 8 | first;
		if ((status & 0xf0) == 0x90 && second)
		{
			const MIDINoteMessage note = { UInt8(status & 0xf), first, second, 0, 0 };
			sounding[key].push_back(track.events.size());
			track.events.emplace_back(now(), kMusicEventType_MIDINoteMessage, &note);
		}
		else if ((status & 0xf0) == 0x90 || (status & 0xf0) == 0x80)
		{
			// the oldest one ends first; an end without a beginning has no meaning
			std::vector<size_t>& notes = sounding[key];
			if (notes.empty())
				continue;
			MusicEvent& event = track.events[notes.front()];
			notes.erase(notes.begin());
			event.as<MIDINoteMessage>().duration = now() - event.time;
			event.as<MIDINoteMessage>().releaseVelocity = (status & 0xf0) == 0x80 ? second : 0;
		}
		else
		{
			const MIDIChannelMessage message = { status, first, second, 0 };
			track.events.emplace_back(now(), kMusicEventType_MIDIChannelMessage, &message);
		}
	}
	track.end = now();
	for (const auto& s : sounding)
		for (size_t i : s.second)
			track.events[i].as<MIDINoteMessage>().duration = track.end - track.events[i].time;
	return true;
}

int channelOf(const MusicEvent& e)
{
	return e.type == kMusicEventType_MIDINoteMessage ? e.as<MIDINoteMessage>().channel : e.type == kMusicEventType_MIDIChannelMessage ? e.as<MIDIChannelMessage>().status & 0xf : -1;
}

} // namespace

OSStatus readMIDIFile(OpaqueMusicSequence& sequence, const UInt8* data, size_t size, bool channelsToTracks)
{
	Reader file = { data, data + size };
	// RIFF may be wrapped around the file: "RIFF" size "RMID" "data" size
	if (size >= 20 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "RMID", 4))
		file.take(20);
	const UInt8* id = file.take(4);
	if (!id || memcmp(id, "MThd", 4))
		return kAudioFileUnsupportedFileTypeError;
	const UInt32 headerSize = file.number(4);
	const UInt8* header = file.take(headerSize);
	if (!header || headerSize < 6)
		return kAudioFileInvalidFileError;
	Reader h = { header, header + headerSize };
	const UInt32 format = h.number(2), trackCount = h.number(2);
	const SInt16 division = SInt16(h.number(2));
	if (format > 2 || division == 0)
		return kAudioFileInvalidFileError;
	Float64 unitsPerTick;	// beats, or seconds
	if (division > 0)
		unitsPerTick = 1.0 / division;
	else
	{
		const int fps = -SInt8(division >> 8), ticks = division & 0xff;
		if (!ticks || (fps != 24 && fps != 25 && fps != 29 && fps != 30 && fps != 40))
			return kAudioFileInvalidFileError;
		unitsPerTick = 1 / ((fps == 29 ? 30000 / 1001.0 : fps) * ticks);
	}

	// everything is read before the sequence is touched
	std::vector<FileTrack> tracks;
	while (tracks.size() < trackCount && file.left() >= 8)
	{
		const UInt8* chunk = file.take(4);
		const UInt32 length = file.number(4);
		const UInt8* contents = file.take(std::min<size_t>(length, file.left()));
		if (memcmp(chunk, "MTrk", 4))
			continue;	// others are to be ignored
		tracks.emplace_back();
		if (!readTrack({ contents, file.at }, unitsPerTick, tracks.back()) || length > size_t(file.at - contents))
			return kAudioFileInvalidFileError;
	}
	if (tracks.size() < trackCount)
		return kAudioFileInvalidFileError;

	sequence.type = division > 0 ? kMusicSequenceType_Beats : kMusicSequenceType_Seconds;
	sequence.resolution = division;
	OpaqueMusicTrack& tempo = sequence.tempo;
	tempo.generation++;

	if (channelsToTracks)
	{
		std::vector<const MusicEvent*> channels[16], others;
		MusicTimeStamp end = 0;
		for (const FileTrack& t : tracks)
		{
			end = std::max(end, t.end);
			for (const MusicEvent& e : t.events)
				(channelOf(e) >= 0 ? channels[channelOf(e)] : others).push_back(&e);
		}
		auto add = [&](const std::vector<const MusicEvent*>& events) {
			OpaqueMusicTrack* track = sequence.newTrack();
			for (const MusicEvent* e : events)
				track->insert(MusicEvent(*e));
			track->fixedLength = end;
		};
		for (const auto& events : channels)
			if (!events.empty())
				add(events);
		if (!others.empty())
			add(others);
	}
	else
		for (size_t i = 0; i < tracks.size(); i++)
		{
			FileTrack& t = tracks[i];
			// the first of several simultaneous tracks may only be a map of the time
			if (format == 1 && i == 0 && std::none_of(t.events.begin(), t.events.end(), [](const MusicEvent& e) { return e.type != kMusicEventType_Meta; }))
			{
				for (MusicEvent& e : t.events)
					tempo.insert(MusicEvent(e));
				continue;
			}
			OpaqueMusicTrack* track = sequence.newTrack();
			for (MusicEvent& e : t.events)
				// where time signatures are looked for
				(e.type == kMusicEventType_Meta && e.as<MIDIMetaEvent>().metaEventType == 0x58 ? tempo : *track).insert(MusicEvent(e));
			track->fixedLength = t.end;
		}
	if (sequence.type == kMusicSequenceType_Beats)
		for (const FileTrack& t : tracks)
			for (const auto& change : t.tempos)
			{
				const ExtendedTempoEvent e = { change.second };
				tempo.insert(MusicEvent(change.first, kMusicEventType_ExtendedTempo, &e));
			}
	return noErr;
}

// MARK: Writing

namespace {

void put(std::vector<UInt8>& out, UInt32 value, int bytes)
{
	while (bytes--)
		out.push_back(value >> (8 * bytes));
}

void putVariable(std::vector<UInt8>& out, UInt32 value)
{
	value = std::min<UInt32>(value, 0x0fffffff);
	for (int shift = 21; shift > 0; shift -= 7)
		if (value >> shift)
			out.push_back(0x80 | (value >> shift & 0x7f));
	out.push_back(value & 0x7f);
}

struct TrackWriter
{
	struct Message { UInt64 tick; int order; std::vector<UInt8> bytes; };
	Float64 ticksPerUnit;
	std::vector<Message> messages;

	UInt64 tick(MusicTimeStamp time) const { return UInt64(std::llround(std::max(0.0, time) * ticksPerUnit)); }

	void add(const MusicEvent& e)
	{
		switch (e.type)
		{
			case kMusicEventType_MIDINoteMessage:
			{
				const MIDINoteMessage& n = e.as<MIDINoteMessage>();
				if (!n.velocity)
					break;	// would be an end
				const UInt64 on = tick(e.time), off = std::max(on, tick(e.time + n.duration));
				messages.push_back({ on, 1, { UInt8(0x90 | n.channel), n.note, n.velocity } });
				// at the same time, what ends goes before what begins, unless it is the same note
				messages.push_back({ off, off == on ? 1 : 0, { UInt8(0x80 | n.channel), n.note, n.releaseVelocity } });
				break;
			}
			case kMusicEventType_MIDIChannelMessage:
			{
				const MIDIChannelMessage& m = e.as<MIDIChannelMessage>();
				std::vector<UInt8> bytes = { m.status, m.data1 };
				if (dataBytes(m.status) == 2)
					bytes.push_back(m.data2);
				messages.push_back({ tick(e.time), 1, bytes });
				break;
			}
			case kMusicEventType_MIDIRawData:
			{
				const MIDIRawData& r = e.as<MIDIRawData>();
				if (!r.length)
					break;
				const bool exclusive = r.data[0] == 0xf0;
				std::vector<UInt8> bytes = { UInt8(exclusive ? 0xf0 : 0xf7) };
				putVariable(bytes, r.length - exclusive);
				bytes.insert(bytes.end(), r.data + exclusive, r.data + r.length);
				messages.push_back({ tick(e.time), 1, bytes });
				break;
			}
			case kMusicEventType_Meta:
			{
				const MIDIMetaEvent& m = e.as<MIDIMetaEvent>();
				std::vector<UInt8> bytes = { 0xff, m.metaEventType };
				putVariable(bytes, m.dataLength);
				bytes.insert(bytes.end(), m.data, m.data + m.dataLength);
				if (m.metaEventType != 0x2f)
					messages.push_back({ tick(e.time), 1, bytes });
				break;
			}
			case kMusicEventType_ExtendedTempo:
			{
				const UInt32 microseconds = std::max(1.0, std::min(16777215.0, std::round(60e6 / e.as<ExtendedTempoEvent>().bpm)));
				std::vector<UInt8> bytes = { 0xff, 0x51, 3 };
				put(bytes, microseconds, 3);
				messages.push_back({ tick(e.time), 1, bytes });
				break;
			}
			// the others have no place in a MIDI file
		}
	}
	void write(std::vector<UInt8>& out, UInt64 end)
	{
		std::stable_sort(messages.begin(), messages.end(), [](const Message& a, const Message& b) { return a.tick != b.tick ? a.tick < b.tick : a.order < b.order; });
		std::vector<UInt8> body;
		UInt64 now = 0;
		for (const Message& m : messages)
		{
			putVariable(body, m.tick - now);
			body.insert(body.end(), m.bytes.begin(), m.bytes.end());
			now = m.tick;
		}
		putVariable(body, end > now ? end - now : 0);
		body.insert(body.end(), { 0xff, 0x2f, 0 });
		out.insert(out.end(), { 'M', 'T', 'r', 'k' });
		put(out, body.size(), 4);
		out.insert(out.end(), body.begin(), body.end());
	}
};

} // namespace

std::vector<UInt8> writeMIDIFile(OpaqueMusicSequence& sequence, SInt16 resolution)
{
	const bool seconds = sequence.type == kMusicSequenceType_Seconds;
	if (!resolution)
		resolution = (sequence.resolution < 0) == seconds && sequence.resolution ? sequence.resolution : seconds ? MusicSequenceSetSMPTEResolution(25, 40) : 480;
	Float64 ticks = resolution;
	if (seconds)
	{
		const int fps = -SInt8(resolution >> 8);
		ticks = (fps == 29 ? 30000 / 1001.0 : fps) * (resolution & 0xff);
	}
	std::vector<UInt8> out = { 'M', 'T', 'h', 'd' };
	put(out, 6, 4);
	put(out, 1, 2);
	put(out, sequence.tracks.size() + 1, 2);
	put(out, UInt16(resolution), 2);

	auto write = [&](const OpaqueMusicTrack& track) {
		TrackWriter writer = { ticks };
		for (const MusicEvent& e : track.events)
			writer.add(e);
		writer.write(out, writer.tick(track.length()));
	};
	write(sequence.tempo);
	for (const auto& t : sequence.tracks)
		write(*t);
	return out;
}
