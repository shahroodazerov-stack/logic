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

#ifndef AUDIOTOOLBOX_MUSICSEQUENCE_H
#define AUDIOTOOLBOX_MUSICSEQUENCE_H
#include <AudioToolbox/MusicPlayer.h>
#include <list>
#include <memory>
#include <mutex>
#include <vector>

struct MusicEvent
{
	MusicTimeStamp time;
	MusicEventType type;
	std::vector<UInt8> data;	// laid out like the public structure of the type

	MusicEvent(MusicTimeStamp time, MusicEventType type, const void* data);
	MusicEvent(const MusicEvent& other);
	MusicEvent& operator=(const MusicEvent& other) = delete;
	~MusicEvent();

	template <typename T> T& as() { return *reinterpret_cast<T*>(data.data()); }
	template <typename T> const T& as() const { return *reinterpret_cast<const T*>(data.data()); }
	Float64 duration() const;

	// Bytes of the structure at `data`, 0 when the type is not known or the contents are not valid
	static size_t size(MusicEventType type, const void* data);
};

struct OpaqueMusicEventIterator
{
	OpaqueMusicTrack* track;
	std::list<MusicEvent>::iterator at;
};

struct OpaqueMusicTrack
{
	OpaqueMusicTrack(OpaqueMusicSequence* sequence, bool tempo = false) : sequence(sequence), isTempo(tempo) {}
	~OpaqueMusicTrack();

	typedef std::list<MusicEvent>::iterator Position;
	Position insert(MusicEvent&& event);	// after those at the same time
	Position erase(Position at);
	Position firstAt(MusicTimeStamp time);	// not before `time`
	MusicTimeStamp length() const;

	OpaqueMusicSequence* const sequence;
	const bool isTempo;
	std::list<MusicEvent> events;			// in the order of time
	std::vector<OpaqueMusicEventIterator*> iterators;
	UInt32 generation = 0;					// changes with the events

	MusicTimeStamp offset = 0, fixedLength = -1;
	MusicTrackLoopInfo loop = { 0, 1 };
	Boolean mute = false, solo = false;
	UInt32 automated = 0;
	AUNode node = 0;
	MIDIEndpointRef endpoint = 0;
};

struct OpaqueMusicSequence
{
	OpaqueMusicSequence();
	~OpaqueMusicSequence();
	OpaqueMusicTrack* newTrack();
	Float64 secondsForBeats(MusicTimeStamp beats);
	MusicTimeStamp beatsForSeconds(Float64 seconds);
	MusicTimeStamp length();

	std::recursive_mutex mutex;
	OpaqueMusicTrack tempo;
	std::vector<std::unique_ptr<OpaqueMusicTrack>> tracks;
	MusicSequenceType type = kMusicSequenceType_Beats;
	SInt16 resolution = 480;
	AUGraph graph = nullptr;
	bool ownsGraph = false;
	UInt32 structure = 0;		// changes with the tracks and their destinations
	void setGraph(AUGraph graph, bool owned);
	MusicSequenceUserCallback callback = nullptr;
	void* callbackData = nullptr;
private:
	struct TempoStep { MusicTimeStamp beats; Float64 seconds, bpm; };
	const std::vector<TempoStep>& tempoMap();
	std::vector<TempoStep> m_map;
	UInt32 m_mapGeneration = 0;
};

// Standard MIDI Files
OSStatus readMIDIFile(OpaqueMusicSequence& sequence, const UInt8* data, size_t size, bool channelsToTracks);
std::vector<UInt8> writeMIDIFile(OpaqueMusicSequence& sequence, SInt16 resolution);

// The one of a sequence that was not given any, null when there is no synthesizer
AUGraph makeDefaultGraph();

// A sequence that goes away is taken from the players that have it
void forgetSequence(OpaqueMusicSequence* sequence);
bool showPlayer(void* object, FILE* out);
#endif
