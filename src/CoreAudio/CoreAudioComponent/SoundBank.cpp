/*
 This file is part of Darling.

 Copyright (C) 2026 Lubos Dolezel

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

// Reads SoundFont 2 banks (SoundFont Technical Specification 2.04), Downloadable Sounds
// (MMA DLS Level 1 v1.1 and Level 2.2), and audio files as instruments.

#include "SoundBank.h"
#include <AudioToolbox/AUComponent.h>
#include <AudioToolbox/AudioUnitProperties.h>
#include <AudioToolbox/ExtendedAudioFile.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <stdio.h>
#include <string.h>

Region::Region()
{
	std::fill(gen, gen + kGeneratorCount, 0);
	gen[kFilterCutoff] = 13500;
	for (int g : { kModLfoDelay, kVibLfoDelay, kModEnvDelay, kModEnvAttack, kModEnvHold, kModEnvDecay, kModEnvRelease,
			kVolEnvDelay, kVolEnvAttack, kVolEnvHold, kVolEnvDecay, kVolEnvRelease })
		gen[g] = -12000;
	gen[kKeynum] = gen[kVelocity] = -1;
	gen[kScaleTuning] = 100;
	gen[kRootKey] = 60;
}

const Program* SoundBank::exact(UInt8 msb, UInt8 lsb, UInt8 number) const
{
	const bool drums = msb == kAUSampler_DefaultPercussionBankMSB;
	if (drums || msb == kAUSampler_DefaultMelodicBankMSB)
		msb = 0;
	for (const Program& p : programs)
		if (p.number == number && p.drums == drums && (drums || (p.msb == msb && p.lsb == lsb)))
			return &p;
	return nullptr;
}

const Program* SoundBank::find(UInt8 msb, UInt8 lsb, UInt8 number, bool drums) const
{
	const UInt8 percussion = kAUSampler_DefaultPercussionBankMSB;
	const Program* p = drums ? exact(percussion, 0, number) : exact(msb, lsb, number);
	if (!p)
		p = drums ? exact(percussion, 0, 0) : exact(0, 0, number);
	if (!p && programs.size() == 1)
		p = &programs[0];
	return p;
}

namespace {

// A part of a file. Reading outside of it gives zeroes.
struct Bytes
{
	const UInt8* data = nullptr;
	size_t size = 0;
	bool bigEndian = false;

	template <typename T> T at(size_t offset) const
	{
		UInt32 v = 0;
		if (offset > size || size - offset < sizeof(T))
			return T();
		for (size_t i = 0; i < sizeof(T); i++)
			v |= UInt32(data[offset + i]) << 8 * (bigEndian ? sizeof(T) - 1 - i : i);
		return T(v);
	}
	Bytes from(size_t offset, size_t length = SIZE_MAX) const
	{
		offset = std::min(offset, size);
		return { data + offset, std::min(length, size - offset), bigEndian };
	}
	bool is(const char* id, size_t offset = 0) const { return offset + 4 <= size && !memcmp(data + offset, id, 4); }
	std::string text(size_t offset = 0, size_t length = SIZE_MAX) const
	{
		const Bytes b = from(offset, length);
		return std::string(reinterpret_cast<const char*>(b.data), strnlen(reinterpret_cast<const char*>(b.data), b.size));
	}
	// Calls f(id, contents) for all chunks; a list goes by its type
	template <typename F> void chunks(F f) const
	{
		for (size_t at = 0; at + 8 <= size;)
		{
			const UInt32 length = this->at<UInt32>(at + 4);
			const Bytes body = from(at + 8, length);
			if (is("LIST", at) && body.size >= 4)
				f(body.from(0, 4), body.from(4));
			else
				f(from(at, 4), body);
			if (length > size - at - 8)
				break;
			at += 8 + size_t(length) + (length & 1);
		}
	}
	Bytes chunk(const char* id) const
	{
		Bytes rv;
		chunks([&](const Bytes& name, const Bytes& body) { if (!rv.data && name.is(id)) rv = body; });
		return rv;
	}
};

// Whether the loop makes sense for the sample
void setLoop(Region& r, LoopMode mode, UInt32 start, UInt32 end)
{
	r.loop = mode != kNoLoop && start < end && end <= r.sample->data.size() ? mode : kNoLoop;
	r.loopStart = start;
	r.loopEnd = end;
}

OSStatus parseSoundFont(const Bytes& file, const SoundBank::Choice* only, SoundBank& bank)
{
	const Bytes hydra = file.chunk("pdta"), sdta = file.chunk("sdta");
	const Bytes phdr = hydra.chunk("phdr"), pbag = hydra.chunk("pbag"), pgen = hydra.chunk("pgen");
	const Bytes inst = hydra.chunk("inst"), ibag = hydra.chunk("ibag"), igen = hydra.chunk("igen"), shdr = hydra.chunk("shdr");
	const Bytes smpl = sdta.chunk("smpl"), sm24 = sdta.chunk("sm24");
	enum { kPhdr = 38, kInst = 22, kBag = 4, kGen = 4, kShdr = 46, kKeyRange = 43, kVelRange = 44, kInstrument = 41, kSampleID = 53 };
	if (phdr.size < 2 * kPhdr || inst.size < 2 * kInst || shdr.size < 2 * kShdr || smpl.size < 2)
		return kAudioUnitErr_InvalidFile;
	bank.name = file.chunk("INFO").chunk("INAM").text();

	const size_t frames = smpl.size / 2;
	const bool has24 = sm24.size >= frames;
	std::map<UInt32, std::shared_ptr<Sample>> samples;
	auto sampleAt = [&](UInt32 index) -> std::shared_ptr<Sample> {
		auto it = samples.find(index);
		if (it != samples.end())
			return it->second;
		std::shared_ptr<Sample> s;
		const Bytes h = shdr.from(size_t(index) * kShdr, kShdr);
		const UInt32 start = h.at<UInt32>(20), end = std::min<size_t>(h.at<UInt32>(24), frames);
		if (h.size == kShdr && start < end && !(h.at<UInt16>(44) & 0x8000))	// not in some ROM
		{
			s = std::make_shared<Sample>();
			s->rate = std::max<UInt32>(400, h.at<UInt32>(36));
			s->data.resize(end - start);
			for (UInt32 i = start; i < end; i++)
				s->data[i - start] = (smpl.at<SInt16>(2 * i) * 256 + (has24 ? sm24.data[i] : 0)) / 8388608.0f;
		}
		return samples[index] = s;
	};

	struct Zone
	{
		UInt8 range[4] = { 0, 127, 0, 127 };
		std::map<UInt16, SInt32> gen;	// SInt32 so that preset values can be added
		int target = -1;
	};
	// Zones first..last; the first one is global if it names no target
	auto zones = [](const Bytes& bags, const Bytes& gens, UInt32 first, UInt32 last, UInt16 target) {
		std::vector<Zone> rv;
		Zone global;
		last = std::min<size_t>(last, bags.size / kBag);
		for (UInt32 b = first; b < last; b++)
		{
			Zone z = global;
			const UInt32 end = std::min<size_t>(bags.at<UInt16>((b + 1) * kBag), gens.size / kGen);
			for (UInt32 g = bags.at<UInt16>(b * kBag); g < end && z.target < 0; g++)
			{
				const UInt16 op = gens.at<UInt16>(g * kGen);
				if (op == kKeyRange || op == kVelRange)
				{
					z.range[op == kKeyRange ? 0 : 2] = gens.at<UInt8>(g * kGen + 2);
					z.range[op == kKeyRange ? 1 : 3] = gens.at<UInt8>(g * kGen + 3);
				}
				else if (op == target)
					z.target = gens.at<UInt16>(g * kGen + 2);
				else if (op <= kRootKey)
					z.gen[op] = gens.at<SInt16>(g * kGen + 2);
			}
			if (z.target >= 0)
				rv.push_back(z);
			else if (b == first)
				global = z;
		}
		return rv;
	};

	for (UInt32 p = 0; p + 1 < phdr.size / kPhdr; p++)
	{
		const Bytes h = phdr.from(p * kPhdr);
		Program program;
		const UInt16 number = h.at<UInt16>(20), bankNumber = h.at<UInt16>(22);
		if (number > 127 || bankNumber > 128)
			continue;
		program.name = h.text(0, 20);
		program.number = number;
		program.drums = bankNumber == 128;
		program.msb = program.drums ? 0 : bankNumber;
		if (only)
		{
			const bool drums = only->msb == kAUSampler_DefaultPercussionBankMSB;
			const UInt8 msb = drums || only->msb == kAUSampler_DefaultMelodicBankMSB ? 0 : only->msb;
			if (number != only->number || drums != program.drums || msb != program.msb || only->lsb)
				continue;
		}
		for (const Zone& pz : zones(pbag, pgen, h.at<UInt16>(24), h.at<UInt16>(24 + kPhdr), kInstrument))
		{
			if (size_t(pz.target) + 1 >= inst.size / kInst)
				continue;
			const Bytes ih = inst.from(pz.target * kInst);
			for (const Zone& iz : zones(ibag, igen, ih.at<UInt16>(20), ih.at<UInt16>(20 + kInst), kSampleID))
			{
				Region r;
				r.keyLow = std::max(pz.range[0], iz.range[0]);
				r.keyHigh = std::min(pz.range[1], iz.range[1]);
				r.velocityLow = std::max(pz.range[2], iz.range[2]);
				r.velocityHigh = std::min(pz.range[3], iz.range[3]);
				if (r.keyLow > r.keyHigh || r.velocityLow > r.velocityHigh || !(r.sample = sampleAt(iz.target)))
					continue;
				const Bytes sh = shdr.from(iz.target * kShdr);
				const UInt8 originalKey = sh.at<UInt8>(40);
				r.gen[kRootKey] = originalKey <= 127 ? originalKey : 60;
				for (auto& g : iz.gen)
					if (g.first != kRootKey || g.second >= 0)
						r.gen[g.first] = g.second;
				// Presets offset what instruments set; these belong to instruments alone (8.5)
				for (auto& g : pz.gen)
					if (g.first > 4 && g.first != 12 && g.first != 45 && g.first != kKeynum && g.first != kVelocity
							&& g.first != 50 && g.first != kSampleModes && g.first < kExclusiveClass)
						r.gen[g.first] += g.second;
				r.gen[kFineTune] += sh.at<SInt8>(41);
				auto offset = [&](int fine, int coarse) { return SInt64(r.gen[fine]) + 32768 * SInt64(r.gen[coarse]); };
				const SInt64 base = sh.at<UInt32>(20), size = r.sample->data.size();
				auto inside = [&](SInt64 v) { return UInt32(std::max<SInt64>(0, std::min(size, v))); };
				r.start = inside(offset(0, 4));
				r.end = inside(size + offset(1, 12));
				const int mode = int(r.gen[kSampleModes]) & 3;
				setLoop(r, mode == 1 ? kLoop : mode == 3 ? kLoopUntilRelease : kNoLoop,
						inside(sh.at<UInt32>(28) - base + offset(2, 45)), inside(sh.at<UInt32>(32) - base + offset(3, 50)));
				if (r.start < r.end)
					program.regions.push_back(r);
			}
		}
		bank.programs.push_back(std::move(program));
	}
	return bank.programs.empty() ? kAudioUnitErr_InvalidPropertyValue : noErr;
}

// Applies the connections of an articulation (DLS 2.2, 1.6 and 2.9)
void articulate(const Bytes& lists, Region& r)
{
	enum { kLfo = 1, kOnVelocity, kKeyNumber, kEg1, kEg2, kVibrato = 9 };
	enum { kToGain = 1, kToPitch = 3, kToPan = 4, kToCutoff = 0x500, kToQ = 0x501 };
	lists.chunks([&](const Bytes& id, const Bytes& art) {
		if (!id.is("art1") && !id.is("art2"))
			return;
		const UInt32 header = art.at<UInt32>(0), count = std::min<size_t>(art.at<UInt32>(4), art.size / 12);
		for (UInt32 i = 0; i < count; i++)
		{
			const Bytes c = art.from(size_t(header) + i * 12, 12);
			const UInt16 source = c.at<UInt16>(0), control = c.at<UInt16>(2), destination = c.at<UInt16>(4);
			const SInt32 raw = c.at<SInt32>(8);
			const Float32 scale = raw == INT32_MIN ? -12000 : raw / 65536.0f;	// the least value stands for no time
			if (c.size < 12 || control)
				continue;	// controllers act as the default modulators say
			Float32* g = r.gen;
			static const struct { UInt16 destination; UInt8 generator, fromKey, fromVelocity; } kPlain[] = {
				{ kToPan, kPan }, { kToCutoff, kFilterCutoff }, { kToQ, kFilterQ }, { kToPitch, kFineTune },
				{ 0x104, kModLfoFrequency }, { 0x105, kModLfoDelay }, { 0x114, kVibLfoFrequency }, { 0x115, kVibLfoDelay },
				{ 0x206, kVolEnvAttack, 0, kVelocityToVolEnvAttack }, { 0x207, kVolEnvDecay, kKeyToVolEnvDecay }, { 0x209, kVolEnvRelease },
				{ 0x20b, kVolEnvDelay }, { 0x20c, kVolEnvHold, kKeyToVolEnvHold },
				{ 0x30a, kModEnvAttack, 0, kVelocityToModEnvAttack }, { 0x30b, kModEnvDecay, kKeyToModEnvDecay }, { 0x30d, kModEnvRelease },
				{ 0x30f, kModEnvDelay }, { 0x310, kModEnvHold, kKeyToModEnvHold },
			};
			if (source == 0 && destination == 0x20a)
				g[kVolEnvSustain] = 960 * (1 - std::max(0.f, std::min(1000.f, scale)) / 1000);	// of a range of 96 dB
			else if (source == 0 && destination == 0x30e)
				g[kModEnvSustain] = 1000 - std::max(0.f, std::min(1000.f, scale));
			else if (source == 0 && destination == kToGain)
				g[kAttenuation] -= scale;
			else if (source == kKeyNumber && destination == kToPitch)
				g[kScaleTuning] = scale / 128;
			else if (source == kLfo && destination == kToPitch)
				g[kModLfoToPitch] = scale;
			else if (source == kLfo && destination == kToGain)
				g[kModLfoToVolume] = scale;
			else if (source == kLfo && destination == kToCutoff)
				g[kModLfoToFilter] = scale;
			else if (source == kVibrato && destination == kToPitch)
				g[kVibLfoToPitch] = scale;
			else if (source == kEg2 && destination == kToPitch)
				g[kModEnvToPitch] = scale;
			else if (source == kEg2 && destination == kToCutoff)
				g[kModEnvToFilter] = scale;
			else for (auto& p : kPlain)
				if (p.destination == destination)
				{
					if (source == 0)
						g[p.generator] = destination == kToPitch ? g[p.generator] + scale : scale;
					else if (source == kKeyNumber && p.fromKey)
						g[p.fromKey] = -scale / 128;	// SoundFont counts down, from key 60
					else if (source == kOnVelocity && p.fromVelocity)
						g[p.fromVelocity] = scale;
				}
		}
	});
	for (int k : { kKeyToVolEnvDecay, kKeyToVolEnvHold, kKeyToModEnvDecay, kKeyToModEnvHold })
	{
		const int time = k == kKeyToVolEnvDecay ? kVolEnvDecay : k == kKeyToVolEnvHold ? kVolEnvHold : k == kKeyToModEnvDecay ? kModEnvDecay : kModEnvHold;
		r.gen[time] -= 60 * r.gen[k];
	}
}

// PCM of 8 or 16 bits, or anything else AudioToolbox might read is not allowed in DLS
std::shared_ptr<Sample> parseWave(const Bytes& wave)
{
	const Bytes fmt = wave.chunk("fmt "), data = wave.chunk("data");
	const UInt16 tag = fmt.at<UInt16>(0), channels = fmt.at<UInt16>(2), bits = fmt.at<UInt16>(14);
	if (tag != 1 || channels != 1 || (bits != 8 && bits != 16) || !data.size)
		return nullptr;
	auto s = std::make_shared<Sample>();
	s->rate = std::max<UInt32>(400, fmt.at<UInt32>(4));
	s->data.resize(data.size / (bits / 8));
	for (size_t i = 0; i < s->data.size(); i++)
		s->data[i] = bits == 8 ? (data.data[i] - 128) / 128.0f : data.at<SInt16>(2 * i) / 32768.0f;
	return s;
}

OSStatus parseDLS(const Bytes& file, const SoundBank::Choice* only, SoundBank& bank)
{
	const Bytes table = file.chunk("ptbl"), pool = file.chunk("wvpl"), instruments = file.chunk("lins");
	if (!table.size || !pool.size || !instruments.size)
		return kAudioUnitErr_InvalidFile;
	bank.name = file.chunk("INFO").chunk("INAM").text();

	struct Wave { std::shared_ptr<Sample> sample; Bytes wsmp; };
	std::map<UInt32, Wave> waves;
	auto waveAt = [&](UInt32 cue) -> Wave& {
		auto it = waves.find(cue);
		if (it == waves.end())
		{
			Wave w;
			if (cue < table.at<UInt32>(4))
			{
				const UInt32 offset = table.at<UInt32>(size_t(table.at<UInt32>(0)) + size_t(cue) * 4);
				const Bytes chunk = pool.from(offset);
				if (chunk.is("LIST") && chunk.is("wave", 8))
				{
					const Bytes wave = chunk.from(12, std::max<UInt32>(4, chunk.at<UInt32>(4)) - 4);
					w.sample = parseWave(wave);
					w.wsmp = wave.chunk("wsmp");
				}
			}
			it = waves.emplace(cue, w).first;
		}
		return it->second;
	};

	instruments.chunks([&](const Bytes& id, const Bytes& ins) {
		if (!id.is("ins "))
			return;
		const Bytes h = ins.chunk("insh");
		const UInt32 b = h.at<UInt32>(4), number = h.at<UInt32>(8);
		if (h.size < 12 || number > 127)
			return;
		Program program;
		program.name = ins.chunk("INFO").chunk("INAM").text();
		program.number = number;
		program.drums = b >> 31;
		program.msb = program.drums ? 0 : b >> 8 & 0x7F;
		program.lsb = b & 0x7F;
		if (only)
		{
			SoundBank probe;
			probe.programs.push_back(program);
			if (!probe.exact(only->msb, only->lsb, only->number))
				return;
		}
		ins.chunk("lrgn").chunks([&](const Bytes& rid, const Bytes& rgn) {
			if (!rid.is("rgn ") && !rid.is("rgn2"))
				return;
			const Bytes rh = rgn.chunk("rgnh"), link = rgn.chunk("wlnk");
			if (rh.size < 12 || link.size < 12)
				return;
			Wave& w = waveAt(link.at<UInt32>(8));
			if (!w.sample)
				return;
			Region r;
			r.sample = w.sample;
			r.end = w.sample->data.size();
			r.keyLow = std::min<UInt16>(127, rh.at<UInt16>(0));
			r.keyHigh = std::min<UInt16>(127, rh.at<UInt16>(2));
			r.velocityLow = std::min<UInt16>(127, rh.at<UInt16>(4));
			r.velocityHigh = std::min<UInt16>(127, rh.at<UInt16>(6));
			if (!r.velocityHigh)
				r.velocityLow = 0, r.velocityHigh = 127;	// level 1 doesn't use them
			r.gen[kExclusiveClass] = rh.at<UInt16>(10);
			r.gen[kVolEnvSustain] = 0;
			r.gen[kModLfoFrequency] = r.gen[kVibLfoFrequency] = -851;	// 5 Hz
			// A region's own articulation replaces the instrument's
			for (const Bytes& level : { ins, rgn })
			{
				const bool own = level.data == rgn.data;
				Bytes a = level.chunk("lar2");
				if (!a.size)
					a = level.chunk("lart");
				if (a.size && (own || (!rgn.chunk("lar2").size && !rgn.chunk("lart").size)))
					articulate(a, r);
			}
			Bytes s = rgn.chunk("wsmp");
			if (!s.size)
				s = w.wsmp;
			if (s.size >= 20)
			{
				r.gen[kRootKey] = std::min<UInt16>(127, s.at<UInt16>(4));
				r.gen[kFineTune] += s.at<SInt16>(6);
				r.gen[kAttenuation] -= s.at<SInt32>(8) / 65536.0f;
				const Bytes loop = s.from(s.at<UInt32>(0), 16);
				if (s.at<UInt32>(16) && loop.size == 16)
				{
					const UInt64 end = UInt64(loop.at<UInt32>(8)) + loop.at<UInt32>(12);
					setLoop(r, loop.at<UInt32>(4) == 1 ? kLoopUntilRelease : kLoop, loop.at<UInt32>(8), std::min<UInt64>(end, UINT32_MAX));
				}
			}
			if (r.keyLow <= r.keyHigh && r.start < r.end)
				program.regions.push_back(r);
		});
		bank.programs.push_back(std::move(program));
	});
	return bank.programs.empty() ? kAudioUnitErr_InvalidPropertyValue : noErr;
}

bool readFile(const std::string& path, std::vector<UInt8>& out)
{
	FILE* f = fopen(path.c_str(), "rb");
	if (!f)
		return false;
	fseeko(f, 0, SEEK_END);
	const off_t size = ftello(f);
	rewind(f);
	const bool ok = size >= 0 && size <= UINT32_MAX;	// what a RIFF can hold
	if (ok)
	{
		out.resize(size);
		out.resize(fread(out.data(), 1, size, f));
	}
	fclose(f);
	return ok;
}

// What WAVE (smpl, inst) and AIFF (INST, MARK) files say about how to play them
struct Playing
{
	bool ranges = false, root = false;
	UInt8 low = 0, high = 127, velocityLow = 0, velocityHigh = 127;
	Float32 key = 60, cents = 0, gain = 0;
	LoopMode loop = kNoLoop;
	UInt32 loopStart = 0, loopEnd = 0;
};

Playing playingInfo(const std::vector<UInt8>& file)
{
	Playing p;
	Bytes b { file.data(), file.size() };
	if (b.is("RIFF") && b.is("WAVE", 8))
	{
		const Bytes smpl = b.from(12).chunk("smpl"), inst = b.from(12).chunk("inst");
		if (smpl.size >= 36)
		{
			p.root = true;
			p.key = std::min<UInt32>(127, smpl.at<UInt32>(12));
			p.cents = -(smpl.at<UInt32>(16) / 4294967296.0 * 100);
			if (smpl.at<UInt32>(28) && smpl.size >= 60 && smpl.at<UInt32>(36 + 4) == 0)
			{
				p.loop = kLoop;
				p.loopStart = smpl.at<UInt32>(36 + 8);
				p.loopEnd = smpl.at<UInt32>(36 + 12) + 1;	// inclusive in the file
			}
		}
		if (inst.size >= 7)
		{
			if (!smpl.size)
				p.key = std::min<UInt8>(127, inst.at<UInt8>(0));
			p.root = p.ranges = true;
			p.gain = inst.at<SInt8>(2);
			p.low = inst.at<UInt8>(3), p.high = inst.at<UInt8>(4), p.velocityLow = inst.at<UInt8>(5), p.velocityHigh = inst.at<UInt8>(6);
		}
	}
	else if (b.is("FORM") && (b.is("AIFF", 8) || b.is("AIFC", 8)))
	{
		b.bigEndian = true;
		const Bytes inst = b.from(12).chunk("INST"), mark = b.from(12).chunk("MARK");
		if (inst.size >= 20)
		{
			p.root = p.ranges = true;
			p.key = std::min<UInt8>(127, inst.at<UInt8>(0));
			p.cents = -inst.at<SInt8>(1);
			p.low = inst.at<UInt8>(2), p.high = inst.at<UInt8>(3), p.velocityLow = inst.at<UInt8>(4), p.velocityHigh = inst.at<UInt8>(5);
			p.gain = inst.at<SInt16>(6);
			std::map<SInt16, UInt32> marks;
			size_t at = 2;
			for (UInt16 n = mark.at<UInt16>(0); n && at + 7 <= mark.size; n--)
			{
				marks[mark.at<SInt16>(at)] = mark.at<UInt32>(at + 2);
				at += 6 + (size_t(mark.at<UInt8>(at + 6)) + 2) / 2 * 2;
			}
			if (inst.at<SInt16>(8) == 1 && marks.count(inst.at<SInt16>(10)) && marks.count(inst.at<SInt16>(12)))
			{
				p.loop = kLoop;
				p.loopStart = marks[inst.at<SInt16>(10)];
				p.loopEnd = marks[inst.at<SInt16>(12)];
			}
		}
	}
	return p;
}

}

OSStatus SoundBank::parse(const std::vector<UInt8>& file, const Choice* only, std::shared_ptr<SoundBank>& out)
{
	const Bytes b { file.data(), file.size() };
	auto bank = std::make_shared<SoundBank>();
	OSStatus status = kAudioUnitErr_UnknownFileType;
	if (b.is("RIFF") && b.is("sfbk", 8))
		status = parseSoundFont(b.from(12), only, *bank);
	else if (b.is("RIFF") && b.is("DLS ", 8))
		status = parseDLS(b.from(12), only, *bank);
	if (status == noErr)
		out = bank;
	return status;
}

OSStatus SoundBank::load(const std::string& path, const Choice* only, std::shared_ptr<SoundBank>& out)
{
	std::vector<UInt8> file;
	return readFile(path, file) ? parse(file, only, out) : OSStatus(kAudioUnitErr_InvalidFile);
}

OSStatus SoundBank::loadAudioFiles(const std::vector<std::string>& paths, std::shared_ptr<SoundBank>& out)
{
	auto bank = std::make_shared<SoundBank>();
	bank->programs.resize(1);
	Program& program = bank->programs[0];
	for (size_t i = 0; i < paths.size(); i++)
	{
		std::vector<UInt8> file;
		if (!readFile(paths[i], file))
			return kAudioUnitErr_InvalidFile;
		Playing p = playingInfo(file);
		CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(paths[i].data()), paths[i].size(), false);
		ExtAudioFileRef audio = nullptr;
		OSStatus status = ExtAudioFileOpenURL(url, &audio);
		CFRelease(url);
		if (status != noErr)
			return kAudioUnitErr_InvalidFile;
		AudioStreamBasicDescription format = {};
		UInt32 size = sizeof(format);
		status = ExtAudioFileGetProperty(audio, kExtAudioFileProperty_FileDataFormat, &size, &format);
		const UInt32 channels = std::max<UInt32>(1, format.mChannelsPerFrame), used = std::min<UInt32>(2, channels);
		format.mFormatID = kAudioFormatLinearPCM;
		format.mFormatFlags = kAudioFormatFlagsNativeFloatPacked;
		format.mBitsPerChannel = 32;
		format.mFramesPerPacket = 1;
		format.mBytesPerFrame = format.mBytesPerPacket = 4 * channels;
		if (status == noErr)
			status = ExtAudioFileSetProperty(audio, kExtAudioFileProperty_ClientDataFormat, sizeof(format), &format);
		std::shared_ptr<Sample> samples[2] = { std::make_shared<Sample>(), std::make_shared<Sample>() };
		std::vector<Float32> buffer(size_t(4096) * channels);
		while (status == noErr)
		{
			UInt32 frames = 4096;
			AudioBufferList list = { 1, { { channels, UInt32(buffer.size() * 4), buffer.data() } } };
			status = ExtAudioFileRead(audio, &frames, &list);
			if (status != noErr || !frames)
				break;
			for (UInt32 c = 0; c < used; c++)
				for (UInt32 f = 0; f < frames; f++)
					samples[c]->data.push_back(buffer[f * channels + c]);
		}
		ExtAudioFileDispose(audio);
		if (status != noErr || samples[0]->data.empty() || format.mSampleRate <= 0)
			return kAudioUnitErr_InvalidFile;
		// Files that don't say where they belong get a key each, from middle C on. Inferred from
		// the documentation, which promises "its own key zone" for each but not which.
		if (paths.size() > 1 && !p.ranges)
		{
			p.low = p.high = std::min<size_t>(127, 60 + i);
			if (!p.root)
				p.key = p.low;
		}
		for (UInt32 c = 0; c < used; c++)
		{
			Region r;
			samples[c]->rate = format.mSampleRate;
			r.sample = samples[c];
			r.end = samples[c]->data.size();
			r.keyLow = p.low, r.keyHigh = p.high, r.velocityLow = p.velocityLow, r.velocityHigh = p.velocityHigh;
			r.gen[kRootKey] = p.key;
			r.gen[kFineTune] = p.cents;
			r.gen[kAttenuation] = -10 * p.gain;
			r.gen[kPan] = used == 1 ? 0 : c ? 500 : -500;
			setLoop(r, p.loop, p.loopStart, p.loopEnd);
			program.regions.push_back(r);
		}
		if (!i)
			program.name = paths[i].substr(paths[i].rfind('/') + 1);
	}
	if (program.regions.empty())
		return kAudioUnitErr_FileNotSpecified;
	bank->name = program.name;
	out = bank;
	return noErr;
}

std::shared_ptr<SoundBank> SoundBank::sine()
{
	auto bank = std::make_shared<SoundBank>();
	auto s = std::make_shared<Sample>();
	const int kLength = 2048, kCycles = 11;
	s->rate = 440 * double(kLength) / kCycles;
	for (int i = 0; i < kLength; i++)
		s->data.push_back(0.5 * sin(2 * M_PI * kCycles * i / kLength));
	Region r;
	r.sample = s;
	r.end = r.loopEnd = kLength;
	r.loop = kLoop;
	r.gen[kRootKey] = 69;
	r.gen[kVolEnvAttack] = -8000;	// 10 ms
	r.gen[kVolEnvRelease] = -3986;	// 100 ms
	bank->name = "Sine";
	bank->programs.resize(1);
	bank->programs[0].name = "Sine";
	bank->programs[0].regions.push_back(r);
	return bank;
}
