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

#ifndef COREMIDI_CONVERSION_H
#define COREMIDI_CONVERSION_H
#include <CoreMIDI/CoreMIDI.h>
#include <functional>
#include <map>
#include <memory>

// How a list of packets is laid out: MIDIPacketList or MIDIEventList.
enum ListFormat : uint32_t { kBytes = 0, kEvents = 1 };

// Number of 32-bit words in the message that starts with this word.
unsigned umpWords(UInt32 first);

// Checks that a list lies entirely within `size` bytes. Returns the bytes it
// uses, or 0 if it is malformed.
size_t packetListSize(const MIDIPacketList* list, size_t size);
size_t eventListSize(const MIDIEventList* list, size_t size);

// Builds packet or event lists of any length, one 64 KiB list at a time.
class ListBuilder
{
public:
	typedef std::function<void(const void* list, size_t size)> Sink;
	ListBuilder(ListFormat format, MIDIProtocolID protocol, Sink sink);
	~ListBuilder() { flush(); }
	// Each call adds whole messages, or a piece of one system exclusive.
	void bytes(MIDITimeStamp time, const Byte* data, size_t length);
	void words(MIDITimeStamp time, const UInt32* data, size_t count);
	void flush();
private:
	void reset();
	ListFormat m_format;
	MIDIProtocolID m_protocol;
	Sink m_sink;
	std::unique_ptr<UInt32[]> m_storage;
	void* m_current;
	bool m_openSysex = false;	// the current packet is an unfinished system exclusive
};

// Translates one MIDI stream between the byte format, MIDI 1.0 UMPs and MIDI
// 2.0 UMPs, following the default translation of M2-104-UM appendix D. It
// keeps what spans packets: running status, unfinished system exclusives,
// bank selects and parameter numbers.
class StreamConverter
{
public:
	typedef std::function<void(const UInt32* words, unsigned count)> Words;
	typedef std::function<void(const Byte* bytes, size_t count)> Bytes;

	// Byte stream to MIDI 1.0 UMPs in group 0.
	void parse(const Byte* data, size_t length, const Words& out);
	// One UMP to the given protocol. Messages without an equivalent vanish.
	void toProtocol(const UInt32* message, MIDIProtocolID protocol, const Words& out);
	// One UMP of either protocol to bytes.
	void toBytes(const UInt32* message, const Bytes& out);

	// A whole list, delivered in the wanted format.
	void convert(ListFormat from, const void* list, ListFormat to, MIDIProtocolID protocol, const ListBuilder::Sink& sink);
private:
	struct Channel
	{
		int bank[2] = { -1, -1 };	// CC 0 and 32
		int number[2] = { -1, -1 };	// parameter number, MSB and LSB
		bool registered = false;
		int data = -1;				// latest CC 6
		bool pending = false;		// it is still waiting for its CC 38
	};
	void upgrade(UInt32 message, const Words& out);
	void downgrade(const UInt32* message, const Words& out);
	void flushParameter(unsigned group, unsigned channel, int lsb, const Words& out);
	void flushParameters(const Words& out);
	void emitSysex(bool end, const Words& out);

	Byte m_status = 0, m_data[2];
	unsigned m_have = 0;
	bool m_sysex = false, m_sysexStarted = false;
	Byte m_sysexData[6];
	unsigned m_sysexCount = 0;
	std::map<unsigned, Channel> m_channels;	// by group * 16 + channel
};

UInt32 scaleUp(UInt32 value, unsigned fromBits, unsigned toBits);

#endif
