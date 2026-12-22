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

#include "Conversion.h"
#include <algorithm>
#include <cstring>

static const size_t kMaxList = 65536;

unsigned umpWords(UInt32 first)
{
	static const unsigned char words[16] = { 1, 1, 1, 2, 2, 4, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4 };
	return words[first >> 28];
}

template <typename List, typename Packet>
static size_t listSize(const List* list, size_t size, Packet* (*next)(const Packet*), size_t header, size_t (*payload)(const Packet*))
{
	const char* const base = reinterpret_cast<const char*>(list);
	if (size < offsetof(List, packet))
		return 0;
	const Packet* p = list->packet;
	size_t used = offsetof(List, packet);
	for (UInt32 i = 0; i < list->numPackets; i++)
	{
		used = reinterpret_cast<const char*>(p) - base;
		if (used + header > size || used + header + payload(p) > size)
			return 0;
		used += header + payload(p);
		p = next(p);
	}
	return used;
}

size_t packetListSize(const MIDIPacketList* list, size_t size)
{
	return listSize<MIDIPacketList, MIDIPacket>(list, size, MIDIPacketNext, offsetof(MIDIPacket, data), [](const MIDIPacket* p) { return size_t(p->length); });
}

size_t eventListSize(const MIDIEventList* list, size_t size)
{
	return listSize<MIDIEventList, MIDIEventPacket>(list, size, MIDIEventPacketNext, offsetof(MIDIEventPacket, words), [](const MIDIEventPacket* p) { return size_t(p->wordCount) * 4; });
}

ListBuilder::ListBuilder(ListFormat format, MIDIProtocolID protocol, Sink sink)
: m_format(format), m_protocol(protocol), m_sink(std::move(sink)), m_storage(new UInt32[kMaxList / 4])
{
	reset();
}

void ListBuilder::reset()
{
	m_openSysex = false;
	if (m_format == kBytes)
		m_current = MIDIPacketListInit(reinterpret_cast<MIDIPacketList*>(m_storage.get()));
	else
		m_current = MIDIEventListInit(reinterpret_cast<MIDIEventList*>(m_storage.get()), m_protocol);
}

void ListBuilder::flush()
{
	if (m_format == kBytes)
	{
		auto* list = reinterpret_cast<MIDIPacketList*>(m_storage.get());
		if (list->numPackets)
			m_sink(list, packetListSize(list, kMaxList));
	}
	else
	{
		auto* list = reinterpret_cast<MIDIEventList*>(m_storage.get());
		if (list->numPackets)
			m_sink(list, eventListSize(list, kMaxList));
	}
	reset();
}

void ListBuilder::bytes(MIDITimeStamp time, const Byte* data, size_t length)
{
	// Realtime bytes may sit between the pieces of a system exclusive.
	const bool sysex = length && (data[0] == 0xF0 || data[0] == 0xF7 || data[0] < 0x80);
	auto* p = static_cast<MIDIPacket*>(m_current);
	if (sysex && data[0] != 0xF0 && m_openSysex && p->timeStamp == time)
	{
		const size_t used = (char*)&p->data[p->length] - (char*)m_storage.get();
		if (p->length + length <= 0xFFFF && used + length <= kMaxList)
		{
			memcpy(&p->data[p->length], data, length);
			p->length += length;
			m_openSysex = data[length - 1] != 0xF7;
			return;
		}
	}
	const size_t kMaxPiece = kMaxList - 64;
	while (length)
	{
		const size_t n = std::min(length, kMaxPiece);
		void* next = MIDIPacketListAdd(reinterpret_cast<MIDIPacketList*>(m_storage.get()), kMaxList, static_cast<MIDIPacket*>(m_current), time, n, data);
		if (!next)
		{
			flush();
			continue;
		}
		m_current = next;
		data += n;
		length -= n;
	}
	m_openSysex = sysex && data[-1] != 0xF7;
}

void ListBuilder::words(MIDITimeStamp time, const UInt32* data, size_t count)
{
	while (count)
	{
		// Packets are filled with whole messages up to their nominal size.
		size_t n = 0;
		while (n < count && n + umpWords(data[n]) <= 64)
			n += umpWords(data[n]);
		n = std::min(n, count);
		void* next = MIDIEventListAdd(reinterpret_cast<MIDIEventList*>(m_storage.get()), kMaxList, static_cast<MIDIEventPacket*>(m_current), time, n, data);
		if (!next)
		{
			flush();
			continue;
		}
		m_current = next;
		data += n;
		count -= n;
	}
}

void StreamConverter::emitSysex(bool end, const Words& out)
{
	if (!end && !m_sysexCount)
		return;
	const UInt8 status = end ? (m_sysexStarted ? kMIDISysExStatusEnd : kMIDISysExStatusComplete)
		: (m_sysexStarted ? kMIDISysExStatusContinue : kMIDISysExStatusStart);
	const MIDIMessage_64 m = MIDI1UPSysExArray(0, status, m_sysexData, m_sysexData + m_sysexCount);
	out(&m.word0, 2);
	m_sysexStarted = !end;
	m_sysexCount = 0;
}

void StreamConverter::parse(const Byte* data, size_t length, const Words& out)
{
	for (size_t i = 0; i < length; i++)
	{
		const Byte b = data[i];
		if (b >= 0xF8)
		{
			const UInt32 m = MIDI1UPSystemCommon(0, b, 0, 0);
			out(&m, 1);
			continue;
		}
		if (b & 0x80)
		{
			// Any other status ends an unterminated system exclusive.
			if (m_sysex)
			{
				emitSysex(true, out);
				m_sysex = m_sysexStarted = false;
			}
			m_have = 0;
			m_status = b;
			if (b == 0xF0)
			{
				m_sysex = true;
				m_status = 0;
			}
			else if (b == 0xF6)
			{
				const UInt32 m = MIDI1UPSystemCommon(0, b, 0, 0);
				out(&m, 1);
				m_status = 0;
			}
			else if (b == 0xF4 || b == 0xF5 || b == 0xF7)
				m_status = 0;
			continue;
		}
		if (m_sysex)
		{
			if (m_sysexCount == 6)
				emitSysex(false, out);
			m_sysexData[m_sysexCount++] = b;
			continue;
		}
		if (!m_status)
			continue;
		m_data[m_have++] = b;
		const Byte high = m_status & 0xF0;
		const unsigned need = (high == 0xC0 || high == 0xD0 || m_status == 0xF1 || m_status == 0xF3) ? 1 : 2;
		if (m_have < need)
			continue;
		const Byte second = need == 2 ? m_data[1] : 0;
		const UInt32 m = high == 0xF0 ? MIDI1UPSystemCommon(0, m_status, m_data[0], second)
			: MIDI1UPChannelVoiceMessage(0, m_status >> 4, m_status, m_data[0], second);
		out(&m, 1);
		m_have = 0;
		if (high == 0xF0)
			m_status = 0;	// system common messages cancel running status
	}
	if (m_sysex)
		emitSysex(false, out);
}

// The bits below the centre repeat so that minimum, centre and maximum of
// both resolutions coincide.
UInt32 scaleUp(UInt32 value, unsigned fromBits, unsigned toBits)
{
	const unsigned shift = toBits - fromBits;
	const UInt32 shifted = value << shift;
	if (value <= (1u << (fromBits - 1)))
		return shifted;
	const unsigned repeatBits = fromBits - 1;
	const UInt32 repeat = value & ((1u << repeatBits) - 1);
	UInt32 result = shifted;
	for (int s = int(shift) - int(repeatBits); ; s -= repeatBits)
	{
		result |= s >= 0 ? repeat << s : repeat >> -s;
		if (s <= 0)
			break;
	}
	return result;
}

void StreamConverter::flushParameter(unsigned group, unsigned channel, int lsb, const Words& out)
{
	Channel& c = m_channels[group * 16 + channel];
	const bool wanted = c.pending || lsb >= 0;
	c.pending = false;
	if (!wanted || c.data < 0 || c.number[0] < 0 || c.number[1] < 0 || (c.number[0] == 127 && c.number[1] == 127))
		return;
	const UInt32 value = scaleUp(c.data << 7 | std::max(lsb, 0), 14, 32);
	const MIDIMessage_64 m = c.registered ? MIDI2RegisteredControl(group, channel, c.number[0], c.number[1], value)
		: MIDI2AssignableControl(group, channel, c.number[0], c.number[1], value);
	out(&m.word0, 2);
}

// Data Entry LSB is optional, so an MSB does not wait for it beyond the end of
// a packet. An LSB that does follow later refines the value.
void StreamConverter::flushParameters(const Words& out)
{
	for (auto& c : m_channels)
			flushParameter(c.first / 16, c.first % 16, -1, out);
}

void StreamConverter::upgrade(UInt32 m, const Words& out)
{
	const unsigned group = (m >> 24) & 0xF, status = (m >> 20) & 0xF, channel = (m >> 16) & 0xF, d1 = (m >> 8) & 0x7F, d2 = m & 0x7F;
	const auto send = [&](const MIDIMessage_64& r) { out(&r.word0, 2); };
	switch (status)
	{
		case kMIDICVStatusNoteOn:
			if (d2)
				return send(MIDI2NoteOn(group, channel, d1, 0, 0, scaleUp(d2, 7, 16)));
			return send(MIDI2NoteOff(group, channel, d1, 0, 0, 0));
		case kMIDICVStatusNoteOff:
			return send(MIDI2NoteOff(group, channel, d1, 0, 0, scaleUp(d2, 7, 16)));
		case kMIDICVStatusPolyPressure:
			return send(MIDI2PolyPressure(group, channel, d1, scaleUp(d2, 7, 32)));
		case kMIDICVStatusChannelPressure:
			return send(MIDI2ChannelPressure(group, channel, scaleUp(d1, 7, 32)));
		case kMIDICVStatusPitchBend:
			return send(MIDI2PitchBend(group, channel, scaleUp(d2 << 7 | d1, 14, 32)));
		case kMIDICVStatusProgramChange:
		{
			const Channel& c = m_channels[group * 16 + channel];
			const bool bank = c.bank[0] >= 0 && c.bank[1] >= 0;
			return send(MIDI2ProgramChange(group, channel, bank, d1, bank ? c.bank[0] : 0, bank ? c.bank[1] : 0));
		}
		case kMIDICVStatusControlChange:
			break;
		default:
			return;
	}
	Channel& c = m_channels[group * 16 + channel];
	switch (d1)
	{
		case 0:
			c.bank[0] = d2;
			if (c.bank[1] < 0)
				c.bank[1] = 0;
			return;
		case 32:
			c.bank[1] = d2;
			if (c.bank[0] < 0)
				c.bank[0] = 0;
			return;
		case 98: case 99: case 100: case 101:
		{
			flushParameter(group, channel, -1, out);
			const bool registered = d1 >= 100;
			if (c.registered != registered)
				c.number[0] = c.number[1] = -1;
			c.registered = registered;
			c.number[(d1 & 1) ? 0 : 1] = d2;
			c.data = -1;
			return;
		}
		case 6:
			flushParameter(group, channel, -1, out);
			c.data = d2;
			c.pending = true;
			return;
		case 38:
			flushParameter(group, channel, d2, out);
			return;
		default:
			return send(MIDI2ControlChange(group, channel, d1, scaleUp(d2, 7, 32)));
	}
}

void StreamConverter::downgrade(const UInt32* m, const Words& out)
{
	const unsigned group = (m[0] >> 24) & 0xF, status = (m[0] >> 20) & 0xF, channel = (m[0] >> 16) & 0xF, b1 = (m[0] >> 8) & 0x7F, b2 = m[0] & 0x7F;
	const auto send = [&](unsigned s, unsigned d1, unsigned d2) {
		const UInt32 r = MIDI1UPChannelVoiceMessage(group, s, channel, d1, d2);
		out(&r, 1);
	};
	const auto control = [&](unsigned d1, unsigned d2) { send(kMIDICVStatusControlChange, d1, d2); };
	switch (status)
	{
		case kMIDICVStatusNoteOn:
			return send(status, b1, std::max<UInt32>(1, m[1] >> 25));
		case kMIDICVStatusNoteOff:
		case kMIDICVStatusPolyPressure:
		case kMIDICVStatusControlChange:
			return send(status, b1, m[1] >> 25);
		case kMIDICVStatusChannelPressure:
			return send(status, m[1] >> 25, 0);
		case kMIDICVStatusPitchBend:
			return send(status, (m[1] >> 18) & 0x7F, m[1] >> 25);
		case kMIDICVStatusProgramChange:
			if (m[0] & kMIDIProgramChangeBankValid)
			{
				control(0, (m[1] >> 8) & 0x7F);
				control(32, m[1] & 0x7F);
			}
			return send(status, (m[1] >> 24) & 0x7F, 0);
		case kMIDICVStatusRegisteredControl:
		case kMIDICVStatusAssignableControl:
		{
			const bool registered = status == kMIDICVStatusRegisteredControl;
			control(registered ? 101 : 99, b1);
			control(registered ? 100 : 98, b2);
			control(6, m[1] >> 25);
			control(38, (m[1] >> 18) & 0x7F);
			return;
		}
		default:
			return;
	}
}

void StreamConverter::toProtocol(const UInt32* m, MIDIProtocolID protocol, const Words& out)
{
	const unsigned type = m[0] >> 28;
	if (type == kMIDIMessageTypeChannelVoice1 && protocol == kMIDIProtocol_2_0)
		upgrade(m[0], out);
	else if (type == kMIDIMessageTypeChannelVoice2 && protocol != kMIDIProtocol_2_0)
		downgrade(m, out);
	else
		out(m, umpWords(m[0]));
}

void StreamConverter::toBytes(const UInt32* m, const Bytes& out)
{
	Byte b[8];
	switch (m[0] >> 28)
	{
		case kMIDIMessageTypeSystem:
		{
			b[0] = m[0] >> 16;
			b[1] = (m[0] >> 8) & 0x7F;
			b[2] = m[0] & 0x7F;
			if (b[0] < 0xF1 || b[0] == 0xF7)
				return;
			return out(b, b[0] == 0xF2 ? 3 : (b[0] == 0xF1 || b[0] == 0xF3) ? 2 : 1);
		}
		case kMIDIMessageTypeChannelVoice1:
		{
			b[0] = m[0] >> 16;
			b[1] = (m[0] >> 8) & 0x7F;
			b[2] = m[0] & 0x7F;
			if (b[0] < 0x80 || b[0] >= 0xF0)
				return;
			return out(b, (b[0] & 0xE0) == 0xC0 ? 2 : 3);
		}
		case kMIDIMessageTypeSysEx:
		{
			const unsigned status = (m[0] >> 20) & 0xF, count = std::min<unsigned>((m[0] >> 16) & 0xF, 6);
			const Byte data[6] = { Byte(m[0] >> 8), Byte(m[0]), Byte(m[1] >> 24), Byte(m[1] >> 16), Byte(m[1] >> 8), Byte(m[1]) };
			unsigned n = 0;
			if (status == kMIDISysExStatusComplete || status == kMIDISysExStatusStart)
				b[n++] = 0xF0;
			for (unsigned i = 0; i < count; i++)
				b[n++] = data[i] & 0x7F;
			if (status == kMIDISysExStatusComplete || status == kMIDISysExStatusEnd)
				b[n++] = 0xF7;
			if (n)
				out(b, n);
			return;
		}
		case kMIDIMessageTypeChannelVoice2:
			return downgrade(m, [&](const UInt32* w, unsigned) { toBytes(w, out); });
		default:
			return;
	}
}

void StreamConverter::convert(ListFormat from, const void* list, ListFormat to, MIDIProtocolID protocol, const ListBuilder::Sink& sink)
{
	ListBuilder builder(to, protocol, sink);
	const auto each = [&](MIDITimeStamp time, const std::function<void(const Words&)>& messages) {
		const Words add = [&](const UInt32* w, unsigned n) { builder.words(time, w, n); };
		messages([&](const UInt32* w, unsigned) {
			if (to == kBytes)
				toBytes(w, [&](const Byte* b, size_t n) { builder.bytes(time, b, n); });
			else
				toProtocol(w, protocol, add);
		});
		if (to == kEvents && protocol == kMIDIProtocol_2_0)
			flushParameters(add);
	};
	if (from == kBytes)
	{
		auto* l = static_cast<const MIDIPacketList*>(list);
		const MIDIPacket* p = l->packet;
		for (UInt32 i = 0; i < l->numPackets; i++, p = MIDIPacketNext(p))
			each(p->timeStamp, [&](const Words& out) { parse(p->data, p->length, out); });
	}
	else
	{
		auto* l = static_cast<const MIDIEventList*>(list);
		const MIDIEventPacket* p = l->packet;
		for (UInt32 i = 0; i < l->numPackets; i++, p = MIDIEventPacketNext(p))
			each(p->timeStamp, [&](const Words& out) {
				for (UInt32 w = 0; w < p->wordCount && w + umpWords(p->words[w]) <= p->wordCount; w += umpWords(p->words[w]))
					out(&p->words[w], umpWords(p->words[w]));
			});
	}
}
