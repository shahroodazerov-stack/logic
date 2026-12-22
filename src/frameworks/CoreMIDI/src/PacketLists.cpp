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

#include <CoreMIDI/CoreMIDI.h>
#include <cstring>

static const ByteCount kMaxListSize = 65536;

MIDIPacket* MIDIPacketListInit(MIDIPacketList* list)
{
	list->numPackets = 0;
	list->packet[0].length = 0;
	return &list->packet[0];
}

// System exclusive data has its packet to itself.
static bool isSysex(const Byte* data)
{
	return data[0] < 0x80 || data[0] == 0xF0 || data[0] == 0xF7;
}

MIDIPacket* MIDIPacketListAdd(MIDIPacketList* list, ByteCount listSize, MIDIPacket* cur, MIDITimeStamp time, ByteCount nData, const Byte* data)
{
	if (listSize > kMaxListSize)
		listSize = kMaxListSize;
	if (!nData)
		return cur;
	const char* const base = reinterpret_cast<const char*>(list);
	MIDIPacket* p = cur;
	if (list->numPackets)
	{
		if (cur->timeStamp == time && cur->length && !isSysex(cur->data) && !isSysex(data) && cur->length + nData <= 0xFFFF)
		{
			if ((const char*)&cur->data[cur->length] - base + nData > listSize)
				return nullptr;
			memcpy(&cur->data[cur->length], data, nData);
			cur->length += nData;
			return cur;
		}
		p = MIDIPacketNext(cur);
	}
	if (nData > 0xFFFF || (const char*)p->data - base + nData > listSize)
		return nullptr;
	p->timeStamp = time;
	p->length = nData;
	memcpy(p->data, data, nData);
	list->numPackets++;
	return p;
}

MIDIEventPacket* MIDIEventListInit(MIDIEventList* list, MIDIProtocolID protocol)
{
	list->protocol = protocol;
	list->numPackets = 0;
	list->packet[0].wordCount = 0;
	return &list->packet[0];
}

MIDIEventPacket* MIDIEventListAdd(MIDIEventList* list, ByteCount listSize, MIDIEventPacket* cur, MIDITimeStamp time, ByteCount wordCount, const UInt32* words)
{
	const ByteCount kNominal = sizeof(cur->words) / sizeof(UInt32);
	if (listSize > kMaxListSize)
		listSize = kMaxListSize;
	if (!wordCount)
		return cur;
	if (wordCount > kMaxListSize)
		return nullptr;
	const char* const base = reinterpret_cast<const char*>(list);
	const ByteCount bytes = wordCount * sizeof(UInt32);
	MIDIEventPacket* p = cur;
	if (list->numPackets)
	{
		if (cur->timeStamp == time && cur->wordCount + wordCount <= kNominal)
		{
			if ((const char*)&cur->words[cur->wordCount] - base + bytes > listSize)
				return nullptr;
			memcpy(&cur->words[cur->wordCount], words, bytes);
			cur->wordCount += wordCount;
			return cur;
		}
		p = MIDIEventPacketNext(cur);
	}
	if ((const char*)p->words - base + bytes > listSize)
		return nullptr;
	p->timeStamp = time;
	p->wordCount = UInt32(wordCount);
	memcpy(p->words, words, bytes);
	list->numPackets++;
	return p;
}
