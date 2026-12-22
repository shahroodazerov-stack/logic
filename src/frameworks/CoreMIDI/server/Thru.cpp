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

#include "Server.h"
#include <algorithm>
#include <cstring>

bool Thru::valid(const void* params, size_t size)
{
	auto* p = static_cast<const MIDIThruConnectionParams*>(params);
	return size >= sizeof(*p) && size >= MIDIThruConnectionParamsSize(p) && p->version == 0
		&& p->numSources <= kMIDIThruConnection_MaxEndpoints && p->numDestinations <= kMIDIThruConnection_MaxEndpoints;
}

bool Thru::isIdentity() const
{
	MIDIThruConnectionParams plain;
	MIDIThruConnectionParamsInitialize(&plain);
	const size_t from = offsetof(MIDIThruConnectionParams, channelMap);
	return !memcmp(reinterpret_cast<const char*>(params()) + from, reinterpret_cast<const char*>(&plain) + from, sizeof(plain) - from);
}

// Applies one transformation to a value of the given width. Parameters of
// control transformations are 14-bit, those of the others as wide as the value.
bool Thru::apply(MIDITransformType type, SInt16 param, int& value, int bits, int shift) const
{
	const int max = (1 << bits) - 1;
	switch (type)
	{
		case kMIDITransform_FilterOut:
			return false;
		case kMIDITransform_Add:
			value += param;
			break;
		case kMIDITransform_Scale:
			value = int((int64_t(value) * param) >> 12);
			break;
		case kMIDITransform_MinValue:
			value = std::max<int>(value, param);
			break;
		case kMIDITransform_MaxValue:
			value = std::min<int>(value, param);
			break;
		case kMIDITransform_MapValue:
			if (param >= 0 && param < params()->numMaps)
			{
				auto* maps = reinterpret_cast<const MIDIValueMap*>(controls() + params()->numControlTransforms);
				value = maps[param].value[(value >> shift) & 0x7F] << shift;
			}
			break;
		default:
			break;
	}
	value = std::min(std::max(value, 0), max);
	return true;
}

static bool isParameter(int type) { return type >= kMIDIControlType_7BitRPN; }
static bool isWide(int type) { return type & 1; }

// Runs a control event, its value at 14 bits, through the matching
// transformations. Returns false if there are none.
bool Thru::transformControl(unsigned group, unsigned channel, int type, unsigned number, int value, const Words& out)
{
	const MIDIControlTransform* t = controls();
	const int count = params()->numControlTransforms;
	bool matched = false;
	const int inType = type;
	const unsigned inNumber = number;
	for (int i = 0; i < count; i++)
	{
		if (t[i].controlType != inType || t[i].controlNumber != inNumber)
			continue;
		matched = true;
		if (t[i].transform == kMIDITransform_MapControl)
		{
			type = t[i].remappedControlType;
			number = t[i].param;
		}
		else if (!apply(t[i].transform, t[i].param, value, 14, 7))
			return true;
	}
	if (!matched)
		return false;
	const auto send = [&](unsigned index, unsigned v) {
		const UInt32 m = MIDI1UPControlChange(group, channel, index, v);
		out(&m, 1);
	};
	if (isParameter(type))
	{
		const bool registered = type < kMIDIControlType_7BitNRPN;
		send(registered ? 101 : 99, number >> 7);
		send(registered ? 100 : 98, number);
		send(6, value >> 7);
		if (isWide(type))
			send(38, value);
	}
	else
	{
		send(number, value >> 7);
		if (isWide(type) && number < 32)
			send(number + 32, value);
	}
	return true;
}

void Thru::control(Stream& s, unsigned group, unsigned channel, unsigned index, unsigned value, const Words& out)
{
	Stream::Channel& c = s.channels[channel];
	bool parameters = false;
	for (int i = 0; i < params()->numControlTransforms; i++)
		parameters |= isParameter(controls()[i].controlType);
	const auto pass = [&](unsigned i, unsigned v) {
		const UInt32 m = MIDI1UPControlChange(group, channel, i, v);
		out(&m, 1);
	};
	if (index >= 98 && index <= 101)
	{
		c.registered = index >= 100;
		c.number[(index & 1) ? 0 : 1] = value;
		// The selection is repeated with each value once values may change parameter.
		if (!parameters)
			pass(index, value);
		return;
	}
	if ((index == 6 || index == 38) && parameters && !(c.number[0] == 0x7F && c.number[1] == 0x7F))
	{
		if (index == 6)
			c.dataMSB = value;
		const unsigned number = c.number[0] << 7 | c.number[1];
		const int narrow = c.registered ? kMIDIControlType_7BitRPN : kMIDIControlType_7BitNRPN;
		const int v = c.dataMSB << 7 | (index == 38 ? value : 0);
		if (transformControl(group, channel, narrow + 1, number, v, out))
			return;
		if (index == 6 && transformControl(group, channel, narrow, number, v, out))
			return;
		pass(c.registered ? 101 : 99, c.number[0]);
		pass(c.registered ? 100 : 98, c.number[1]);
		pass(index, value);
		return;
	}
	if (index < 64)
	{
		const unsigned n = index & 31;
		if (index < 32)
			c.msb[n] = value;
		if (transformControl(group, channel, kMIDIControlType_14Bit, n, c.msb[n] << 7 | (index < 32 ? 0 : value), out))
			return;
	}
	if (!transformControl(group, channel, kMIDIControlType_7Bit, index, value << 7, out))
		pass(index, value);
}

void Thru::message(Stream& s, UInt32 m, const Words& out)
{
	const MIDIThruConnectionParams* p = params();
	const unsigned type = m >> 28, group = (m >> 24) & 0xF;
	if (type == kMIDIMessageTypeSystem)
	{
		const unsigned status = (m >> 16) & 0xFF;
		if ((status == kMIDIStatusMTC && p->filterOutMTC) || (status == kMIDIStatusTuneRequest && p->filterOutTuneRequest)
			|| (status >= kMIDIStatusTimingClock && status <= kMIDIStatusStop && p->filterOutBeatClock))
			return;
		out(&m, 1);
		return;
	}
	const unsigned status = (m >> 20) & 0xF, channel = p->channelMap[(m >> 16) & 0xF];
	if (channel > 15)
		return;
	int d1 = (m >> 8) & 0x7F, d2 = m & 0x7F;
	switch (status)
	{
		case kMIDICVStatusNoteOff:
		case kMIDICVStatusNoteOn:
		case kMIDICVStatusPolyPressure:
			if (d1 < p->lowNote || d1 > p->highNote)
				return;
			if (status == kMIDICVStatusNoteOn && d2 && (d2 < p->lowVelocity || d2 > p->highVelocity))
				return;
			if (!apply(p->noteNumber.transform, p->noteNumber.param, d1, 7))
				return;
			if (status == kMIDICVStatusPolyPressure)
			{
				if (!apply(p->keyPressure.transform, p->keyPressure.param, d2, 7))
					return;
			}
			else if (status == kMIDICVStatusNoteOn && d2)
			{
				if (!apply(p->velocity.transform, p->velocity.param, d2, 7))
					return;
				d2 = std::max(d2, 1);	// still a note on
			}
			break;
		case kMIDICVStatusControlChange:
			if (!p->filterOutAllControls)
				control(s, group, channel, d1, d2, out);
			return;
		case kMIDICVStatusProgramChange:
			if (!apply(p->programChange.transform, p->programChange.param, d1, 7))
				return;
			break;
		case kMIDICVStatusChannelPressure:
			if (!apply(p->channelPressure.transform, p->channelPressure.param, d1, 7))
				return;
			break;
		case kMIDICVStatusPitchBend:
		{
			int bend = d2 << 7 | d1;
			if (!apply(p->pitchBend.transform, p->pitchBend.param, bend, 14, 7))
				return;
			d1 = bend & 0x7F;
			d2 = bend >> 7;
			break;
		}
	}
	const UInt32 r = MIDI1UPChannelVoiceMessage(group, status, channel, d1, d2);
	out(&r, 1);
}

void Thru::transform(uint32_t source, ListFormat format, const void* list, const ListBuilder::Sink& sink)
{
	Stream& s = m_streams[source];
	ListBuilder result(kEvents, kMIDIProtocol_1_0, sink);
	s.converter.convert(format, list, kEvents, kMIDIProtocol_1_0, [&](const void* converted, size_t) {
		auto* l = static_cast<const MIDIEventList*>(converted);
		const MIDIEventPacket* p = l->packet;
		for (UInt32 i = 0; i < l->numPackets; i++, p = MIDIEventPacketNext(p))
		{
			const Words out = [&](const UInt32* w, unsigned n) { result.words(p->timeStamp, w, n); };
			for (UInt32 w = 0; w < p->wordCount; w += umpWords(p->words[w]))
			{
				const unsigned type = p->words[w] >> 28;
				if (type == kMIDIMessageTypeSystem || type == kMIDIMessageTypeChannelVoice1)
					message(s, p->words[w], out);
				else if ((type != kMIDIMessageTypeSysEx && type != kMIDIMessageTypeData128) || !params()->filterOutSysEx)
					out(&p->words[w], umpWords(p->words[w]));
			}
		}
	});
}
