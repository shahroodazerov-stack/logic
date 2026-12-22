/*
 This file is part of Darling.

 Copyright (C) 2019 Lubos Dolezel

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
#include <AudioToolbox/AudioCodec.h>
#include <AudioToolbox/AudioConverter.h>
#include <AudioToolbox/AudioFormat.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include "AudioFileObject.h"
#include "Codec.h"

// ---------------------------------------------------------------- channel layouts

enum : UInt32 { L = 1, R, C, LFE, Ls, Rs, Lc, Rc, Cs, Lsd, Rsd, Ts, Vhl, Vhc, Vhr, Tbl, Tbc, Tbr,
	Rls = 33, Rrs, Lw, Rw, LFE2, Lt, Rt, HI, Nar, Mono, Csd = 44, Haptic };

struct TagLayout { UInt32 tag; std::vector<UInt32> labels; const char* name; };

// The channel orders CoreAudioTypes.h documents for each tag. Where several
// tags describe the same channels in the same order, the first is preferred.
static const std::vector<TagLayout>& tagLayouts()
{
	static const std::vector<TagLayout> table = {
		{ kAudioChannelLayoutTag_Mono, { Mono }, "Mono" },
		{ kAudioChannelLayoutTag_Stereo, { L, R }, "Stereo" },
		{ kAudioChannelLayoutTag_StereoHeadphones, { kAudioChannelLabel_HeadphonesLeft, kAudioChannelLabel_HeadphonesRight }, "Stereo Headphones" },
		{ kAudioChannelLayoutTag_MatrixStereo, { Lt, Rt }, "Matrix Stereo" },
		{ kAudioChannelLayoutTag_MidSide, { kAudioChannelLabel_MS_Mid, kAudioChannelLabel_MS_Side }, "Mid/Side" },
		{ kAudioChannelLayoutTag_XY, { kAudioChannelLabel_XY_X, kAudioChannelLabel_XY_Y }, "X/Y" },
		{ kAudioChannelLayoutTag_Binaural, { kAudioChannelLabel_HeadphonesLeft, kAudioChannelLabel_HeadphonesRight }, "Binaural" },
		{ kAudioChannelLayoutTag_Ambisonic_B_Format, { kAudioChannelLabel_Ambisonic_W, kAudioChannelLabel_Ambisonic_X, kAudioChannelLabel_Ambisonic_Y, kAudioChannelLabel_Ambisonic_Z }, "Ambisonic B-Format" },
		{ kAudioChannelLayoutTag_Quadraphonic, { L, R, Ls, Rs }, "Quadraphonic" },
		{ kAudioChannelLayoutTag_Pentagonal, { L, R, Ls, Rs, C }, "Pentagonal" },
		{ kAudioChannelLayoutTag_Hexagonal, { L, R, Ls, Rs, C, Cs }, "Hexagonal" },
		{ kAudioChannelLayoutTag_Octagonal, { L, R, Ls, Rs, C, Cs, Lw, Rw }, "Octagonal" },
		{ kAudioChannelLayoutTag_Cube, { L, R, Ls, Rs, Vhl, Vhr, Tbl, Tbr }, "Cube" },
		{ kAudioChannelLayoutTag_MPEG_3_0_A, { L, R, C }, "3.0" },
		{ kAudioChannelLayoutTag_MPEG_3_0_B, { C, L, R }, "3.0" },
		{ kAudioChannelLayoutTag_MPEG_4_0_A, { L, R, C, Cs }, "4.0" },
		{ kAudioChannelLayoutTag_MPEG_4_0_B, { C, L, R, Cs }, "4.0" },
		{ kAudioChannelLayoutTag_MPEG_5_0_A, { L, R, C, Ls, Rs }, "5.0" },
		{ kAudioChannelLayoutTag_MPEG_5_0_B, { L, R, Ls, Rs, C }, "5.0" },
		{ kAudioChannelLayoutTag_MPEG_5_0_C, { L, C, R, Ls, Rs }, "5.0" },
		{ kAudioChannelLayoutTag_MPEG_5_0_D, { C, L, R, Ls, Rs }, "5.0" },
		{ kAudioChannelLayoutTag_MPEG_5_1_A, { L, R, C, LFE, Ls, Rs }, "5.1" },
		{ kAudioChannelLayoutTag_MPEG_5_1_B, { L, R, Ls, Rs, C, LFE }, "5.1" },
		{ kAudioChannelLayoutTag_MPEG_5_1_C, { L, C, R, Ls, Rs, LFE }, "5.1" },
		{ kAudioChannelLayoutTag_MPEG_5_1_D, { C, L, R, Ls, Rs, LFE }, "5.1" },
		{ kAudioChannelLayoutTag_MPEG_6_1_A, { L, R, C, LFE, Ls, Rs, Cs }, "6.1" },
		{ kAudioChannelLayoutTag_MPEG_7_1_A, { L, R, C, LFE, Ls, Rs, Lc, Rc }, "7.1" },
		{ kAudioChannelLayoutTag_MPEG_7_1_B, { C, Lc, Rc, L, R, Ls, Rs, LFE }, "7.1" },
		{ kAudioChannelLayoutTag_MPEG_7_1_C, { L, R, C, LFE, Ls, Rs, Rls, Rrs }, "7.1" },
		{ kAudioChannelLayoutTag_Emagic_Default_7_1, { L, R, Ls, Rs, C, LFE, Lc, Rc }, "7.1" },
		{ kAudioChannelLayoutTag_SMPTE_DTV, { L, R, C, LFE, Ls, Rs, Lt, Rt }, "SMPTE DTV" },
		{ kAudioChannelLayoutTag_ITU_2_1, { L, R, Cs }, "3.0" },
		{ kAudioChannelLayoutTag_ITU_2_2, { L, R, Ls, Rs }, "4.0" },
		{ kAudioChannelLayoutTag_DVD_4, { L, R, LFE }, "2.1" },
		{ kAudioChannelLayoutTag_DVD_5, { L, R, LFE, Cs }, "3.1" },
		{ kAudioChannelLayoutTag_DVD_6, { L, R, LFE, Ls, Rs }, "4.1" },
		{ kAudioChannelLayoutTag_DVD_10, { L, R, C, LFE }, "3.1" },
		{ kAudioChannelLayoutTag_DVD_11, { L, R, C, LFE, Cs }, "4.1" },
		{ kAudioChannelLayoutTag_DVD_18, { L, R, Ls, Rs, LFE }, "4.1" },
		{ kAudioChannelLayoutTag_AudioUnit_6_0, { L, R, Ls, Rs, C, Cs }, "6.0" },
		{ kAudioChannelLayoutTag_AudioUnit_7_0, { L, R, Ls, Rs, C, Rls, Rrs }, "7.0" },
		{ kAudioChannelLayoutTag_AudioUnit_7_0_Front, { L, R, Ls, Rs, C, Lc, Rc }, "7.0" },
		{ kAudioChannelLayoutTag_AAC_6_0, { C, L, R, Ls, Rs, Cs }, "6.0" },
		{ kAudioChannelLayoutTag_AAC_6_1, { C, L, R, Ls, Rs, Cs, LFE }, "6.1" },
		{ kAudioChannelLayoutTag_AAC_7_0, { C, L, R, Ls, Rs, Rls, Rrs }, "7.0" },
		{ kAudioChannelLayoutTag_AAC_7_1_B, { C, L, R, Ls, Rs, Rls, Rrs, LFE }, "7.1" },
		{ kAudioChannelLayoutTag_AAC_7_1_C, { C, L, R, Ls, Rs, LFE, Vhl, Vhr }, "7.1" },
		{ kAudioChannelLayoutTag_AAC_Octagonal, { C, L, R, Ls, Rs, Rls, Rrs, Cs }, "8.0" },
		{ kAudioChannelLayoutTag_TMH_10_2_std, { L, R, C, Vhc, Lsd, Rsd, Ls, Rs, Vhl, Vhr, Lw, Rw, Csd, Cs, LFE, LFE2 }, "10.2" },
		{ kAudioChannelLayoutTag_TMH_10_2_full, { L, R, C, Vhc, Lsd, Rsd, Ls, Rs, Vhl, Vhr, Lw, Rw, Csd, Cs, LFE, LFE2, Lc, Rc, HI, Nar, Haptic }, "10.2" },
		{ kAudioChannelLayoutTag_AC3_1_0_1, { C, LFE }, "1.1" },
		{ kAudioChannelLayoutTag_AC3_3_0, { L, C, R }, "3.0" },
		{ kAudioChannelLayoutTag_AC3_3_1, { L, C, R, Cs }, "4.0" },
		{ kAudioChannelLayoutTag_AC3_3_0_1, { L, C, R, LFE }, "3.1" },
		{ kAudioChannelLayoutTag_AC3_2_1_1, { L, R, Cs, LFE }, "3.1" },
		{ kAudioChannelLayoutTag_AC3_3_1_1, { L, C, R, Cs, LFE }, "4.1" },
		{ kAudioChannelLayoutTag_EAC_6_0_A, { L, C, R, Ls, Rs, Cs }, "6.0" },
		{ kAudioChannelLayoutTag_EAC_7_0_A, { L, C, R, Ls, Rs, Rls, Rrs }, "7.0" },
		{ kAudioChannelLayoutTag_EAC3_6_1_A, { L, C, R, Ls, Rs, LFE, Cs }, "6.1" },
		{ kAudioChannelLayoutTag_EAC3_6_1_B, { L, C, R, Ls, Rs, LFE, Ts }, "6.1" },
		{ kAudioChannelLayoutTag_EAC3_6_1_C, { L, C, R, Ls, Rs, LFE, Vhc }, "6.1" },
		{ kAudioChannelLayoutTag_EAC3_7_1_A, { L, C, R, Ls, Rs, LFE, Rls, Rrs }, "7.1" },
		{ kAudioChannelLayoutTag_EAC3_7_1_B, { L, C, R, Ls, Rs, LFE, Lc, Rc }, "7.1" },
		{ kAudioChannelLayoutTag_EAC3_7_1_C, { L, C, R, Ls, Rs, LFE, Lsd, Rsd }, "7.1" },
		{ kAudioChannelLayoutTag_EAC3_7_1_D, { L, C, R, Ls, Rs, LFE, Lw, Rw }, "7.1" },
		{ kAudioChannelLayoutTag_EAC3_7_1_E, { L, C, R, Ls, Rs, LFE, Vhl, Vhr }, "7.1" },
		{ kAudioChannelLayoutTag_EAC3_7_1_F, { L, C, R, Ls, Rs, LFE, Cs, Ts }, "7.1" },
		{ kAudioChannelLayoutTag_EAC3_7_1_G, { L, C, R, Ls, Rs, LFE, Cs, Vhc }, "7.1" },
		{ kAudioChannelLayoutTag_EAC3_7_1_H, { L, C, R, Ls, Rs, LFE, Ts, Vhc }, "7.1" },
		{ kAudioChannelLayoutTag_DTS_3_1, { C, L, R, LFE }, "3.1" },
		{ kAudioChannelLayoutTag_DTS_4_1, { C, L, R, Cs, LFE }, "4.1" },
		{ kAudioChannelLayoutTag_DTS_6_0_A, { Lc, Rc, L, R, Ls, Rs }, "6.0" },
		{ kAudioChannelLayoutTag_DTS_6_0_B, { C, L, R, Rls, Rrs, Ts }, "6.0" },
		{ kAudioChannelLayoutTag_DTS_6_0_C, { C, Cs, L, R, Rls, Rrs }, "6.0" },
		{ kAudioChannelLayoutTag_DTS_6_1_A, { Lc, Rc, L, R, Ls, Rs, LFE }, "6.1" },
		{ kAudioChannelLayoutTag_DTS_6_1_B, { C, L, R, Rls, Rrs, Ts, LFE }, "6.1" },
		{ kAudioChannelLayoutTag_DTS_6_1_C, { C, Cs, L, R, Rls, Rrs, LFE }, "6.1" },
		{ kAudioChannelLayoutTag_DTS_6_1_D, { C, L, R, Ls, Rs, LFE, Cs }, "6.1" },
		{ kAudioChannelLayoutTag_DTS_7_0, { Lc, C, Rc, L, R, Ls, Rs }, "7.0" },
		{ kAudioChannelLayoutTag_DTS_7_1, { Lc, C, Rc, L, R, Ls, Rs, LFE }, "7.1" },
		{ kAudioChannelLayoutTag_DTS_8_0_A, { Lc, Rc, L, R, Ls, Rs, Rls, Rrs }, "8.0" },
		{ kAudioChannelLayoutTag_DTS_8_0_B, { Lc, C, Rc, L, R, Ls, Cs, Rs }, "8.0" },
		{ kAudioChannelLayoutTag_DTS_8_1_A, { Lc, Rc, L, R, Ls, Rs, Rls, Rrs, LFE }, "8.1" },
		{ kAudioChannelLayoutTag_DTS_8_1_B, { Lc, C, Rc, L, R, Ls, Cs, Rs, LFE }, "8.1" },
	};
	return table;
}

static const size_t kLayoutHeader = offsetof(AudioChannelLayout, mChannelDescriptions);
static const UInt32 kMostChannels = 0xffff;

static bool labelsForTag(UInt32 tag, std::vector<UInt32>* out)
{
	const UInt32 n = tag & 0xffff;
	switch (tag & 0xffff0000)
	{
		case kAudioChannelLayoutTag_DiscreteInOrder:
			for (UInt32 i = 0; i < n; i++)
				out->push_back(kAudioChannelLabel_Discrete_0 | i);
			return n;
		case kAudioChannelLayoutTag_HOA_ACN_SN3D: case kAudioChannelLayoutTag_HOA_ACN_N3D:
			for (UInt32 i = 0; i < n; i++)
				out->push_back(kAudioChannelLabel_HOA_ACN_0 | i);
			return n;
		case kAudioChannelLayoutTag_Unknown:
			out->assign(n, kAudioChannelLabel_Unknown);
			return n;
	}
	for (const TagLayout& t : tagLayouts())
		if (t.tag == tag)
			return *out = t.labels, true;
	return false;
}

static OSStatus labelsForLayout(const AudioChannelLayout* l, size_t size, std::vector<UInt32>* out)
{
	out->clear();
	if (!l)
		return kAudio_ParamError;
	if (size < kLayoutHeader)
		return kAudioFormatBadSpecifierSizeError;
	if (l->mChannelLayoutTag == kAudioChannelLayoutTag_UseChannelBitmap)
	{
		for (UInt32 i = 0; i < 18; i++)
			if (l->mChannelBitmap >> i & 1)
				out->push_back(i + 1);
		return out->empty() || l->mChannelBitmap >> 18 ? OSStatus(kAudioFormatUnsupportedDataFormatError) : OSStatus(noErr);
	}
	if (l->mChannelLayoutTag == kAudioChannelLayoutTag_UseChannelDescriptions)
	{
		if (l->mNumberChannelDescriptions > (size - kLayoutHeader) / sizeof(AudioChannelDescription))
			return kAudioFormatBadSpecifierSizeError;
		for (UInt32 i = 0; i < l->mNumberChannelDescriptions; i++)
			out->push_back(l->mChannelDescriptions[i].mChannelLabel);
		return out->empty() || out->size() > kMostChannels ? OSStatus(kAudioFormatUnsupportedDataFormatError) : OSStatus(noErr);
	}
	return labelsForTag(l->mChannelLayoutTag, out) ? OSStatus(noErr) : OSStatus(kAudioFormatUnsupportedDataFormatError);
}

// Layouts reached through a pointer carry their own size.
static OSStatus labelsForLayout(const AudioChannelLayout* l, std::vector<UInt32>* out)
{
	return labelsForLayout(l, SIZE_MAX, out);
}

static const TagLayout* tagForLabels(const std::vector<UInt32>& labels)
{
	for (const TagLayout& t : tagLayouts())
		if (t.labels == labels)
			return &t;
	return nullptr;
}

static std::vector<uint8_t> describe(const std::vector<UInt32>& labels)
{
	std::vector<uint8_t> b(kLayoutHeader + labels.size() * sizeof(AudioChannelDescription));
	auto* l = reinterpret_cast<AudioChannelLayout*>(b.data());
	l->mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions;
	l->mNumberChannelDescriptions = labels.size();
	for (size_t i = 0; i < labels.size(); i++)
		l->mChannelDescriptions[i].mChannelLabel = labels[i];
	return b;
}

static std::string labelName(UInt32 label, bool brief)
{
	static const std::map<UInt32, std::pair<const char*, const char*>> names = {
		{ L, { "Left", "L" } }, { R, { "Right", "R" } }, { C, { "Center", "C" } }, { LFE, { "LFE", "LFE" } }, { Ls, { "Left Surround", "Ls" } }, { Rs, { "Right Surround", "Rs" } },
		{ Lc, { "Left Center", "Lc" } }, { Rc, { "Right Center", "Rc" } }, { Cs, { "Center Surround", "Cs" } }, { Lsd, { "Left Surround Direct", "Lsd" } }, { Rsd, { "Right Surround Direct", "Rsd" } },
		{ Ts, { "Top Center Surround", "Ts" } }, { Vhl, { "Vertical Height Left", "Vhl" } }, { Vhc, { "Vertical Height Center", "Vhc" } }, { Vhr, { "Vertical Height Right", "Vhr" } },
		{ Tbl, { "Top Back Left", "Tbl" } }, { Tbc, { "Top Back Center", "Tbc" } }, { Tbr, { "Top Back Right", "Tbr" } }, { Rls, { "Rear Surround Left", "Rls" } }, { Rrs, { "Rear Surround Right", "Rrs" } },
		{ Lw, { "Left Wide", "Lw" } }, { Rw, { "Right Wide", "Rw" } }, { LFE2, { "LFE 2", "LFE2" } }, { Lt, { "Left Total", "Lt" } }, { Rt, { "Right Total", "Rt" } }, { HI, { "Hearing Impaired", "HI" } },
		{ Nar, { "Narration", "N" } }, { Mono, { "Mono", "M" } }, { kAudioChannelLabel_DialogCentricMix, { "Dialog Centric Mix", "D" } }, { Csd, { "Center Surround Direct", "Csd" } }, { Haptic, { "Haptic", "H" } },
		{ kAudioChannelLabel_Ambisonic_W, { "Ambisonic W", "W" } }, { kAudioChannelLabel_Ambisonic_X, { "Ambisonic X", "X" } }, { kAudioChannelLabel_Ambisonic_Y, { "Ambisonic Y", "Y" } }, { kAudioChannelLabel_Ambisonic_Z, { "Ambisonic Z", "Z" } },
		{ kAudioChannelLabel_MS_Mid, { "Mid", "Mid" } }, { kAudioChannelLabel_MS_Side, { "Side", "Side" } }, { kAudioChannelLabel_XY_X, { "X", "X" } }, { kAudioChannelLabel_XY_Y, { "Y", "Y" } },
		{ kAudioChannelLabel_HeadphonesLeft, { "Headphones Left", "HpL" } }, { kAudioChannelLabel_HeadphonesRight, { "Headphones Right", "HpR" } }, { kAudioChannelLabel_ClickTrack, { "Click Track", "Click" } },
		{ kAudioChannelLabel_ForeignLanguage, { "Foreign Language", "FL" } }, { kAudioChannelLabel_Unused, { "Unused", "-" } }, { kAudioChannelLabel_Discrete, { "Discrete", "D" } },
		{ kAudioChannelLabel_UseCoordinates, { "Coordinates", "Crd" } } };
	const auto it = names.find(label);
	if (it != names.end())
		return brief ? it->second.second : it->second.first;
	if (label >> 16 == 1)
		return (brief ? "D" : "Discrete ") + std::to_string(label & 0xffff);
	if (label >> 16 == 2)
		return (brief ? "ACN" : "Ambisonic ACN ") + std::to_string(label & 0xffff);
	return brief ? "?" : "Unknown";
}

static bool isLowFrequency(UInt32 label) { return label == LFE || label == LFE2; }

static std::string layoutName(const std::vector<UInt32>& labels, UInt32 tag, bool simple)
{
	std::string name;
	for (const TagLayout& t : tagLayouts())
		if (t.tag == tag)
			name = t.name;
	if (name.empty())
		if (const TagLayout* t = tagForLabels(labels))
			name = t->name;
	if (name.empty())
	{
		const bool discrete = std::all_of(labels.begin(), labels.end(), [](UInt32 l) { return l >> 16 == 1 || l == kAudioChannelLabel_Unknown; });
		const size_t low = std::count_if(labels.begin(), labels.end(), isLowFrequency);
		name = discrete ? "Discrete " + std::to_string(labels.size()) : std::to_string(labels.size() - low) + "." + std::to_string(low);
	}
	if (simple || labels.size() < 2)
		return name;
	name += " (";
	for (size_t i = 0; i < labels.size(); i++)
		name += (i ? " " : "") + labelName(labels[i], true);
	return name + ")";
}

// ---------------------------------------------------------------- mixing

// Degrees clockwise from the front, in the horizontal plane (ITU-R BS.775 and BS.2051).
static bool azimuth(UInt32 label, double* degrees)
{
	static const std::map<UInt32, double> angles = { { C, 0 }, { Mono, 0 }, { L, -30 }, { R, 30 }, { Lc, -15 }, { Rc, 15 }, { Lw, -60 }, { Rw, 60 }, { Lsd, -90 }, { Rsd, 90 }, { Ls, -110 }, { Rs, 110 },
		{ Rls, -150 }, { Rrs, 150 }, { Cs, 180 }, { Csd, 180 }, { kAudioChannelLabel_HeadphonesLeft, -90 }, { kAudioChannelLabel_HeadphonesRight, 90 } };
	const auto it = angles.find(label);
	if (it == angles.end())
		return false;
	*degrees = it->second;
	return true;
}

static double wrapped(double degrees) { return degrees - 360 * std::floor((degrees + 180) / 360); }

static OSStatus pan(const AudioPanningInfo& p, std::vector<Float32>* gains)
{
	std::vector<UInt32> labels;
	if (const OSStatus err = labelsForLayout(p.mOutputChannelMap, &labels))
		return err;
	if (p.mPanningMode != kPanningMode_SoundField && p.mPanningMode != kPanningMode_VectorBasedPanning)
		return kAudio_ParamError;
	for (Float32 v : p.mCoordinates)
		if (!std::isfinite(v))
			return kAudio_ParamError;
	double angle = p.mCoordinates[0], elevation = p.mCoordinates[1];
	if (p.mCoordinateFlags & kAudioChannelFlags_RectangularCoordinates)
	{
		angle = std::atan2(p.mCoordinates[0], p.mCoordinates[1]) * 180 / M_PI;
		elevation = std::atan2(p.mCoordinates[2], std::hypot(p.mCoordinates[0], p.mCoordinates[1])) * 180 / M_PI;
	}
	angle = wrapped(angle);
	gains->assign(labels.size(), 0);
	std::vector<std::pair<double, size_t>> ring;		// speakers by angle
	for (size_t i = 0; i < labels.size(); i++)
	{
		double a;
		if (azimuth(labels[i], &a))
			ring.push_back({ wrapped(a), i });
	}
	if (ring.empty())
		return kAudioFormatUnsupportedDataFormatError;
	std::sort(ring.begin(), ring.end());
	std::vector<double> g(ring.size());
	if (p.mPanningMode == kPanningMode_SoundField)
	{
		// A first-order sound field, heard by each speaker as a virtual microphone.
		const double width = std::cos(elevation * M_PI / 180);
		for (size_t i = 0; i < ring.size(); i++)
			g[i] = (1 + 2 * width * std::cos((angle - ring[i].first) * M_PI / 180)) / ring.size();
	}
	else if (ring.size() == 1)
		g[0] = 1;
	else
	{
		size_t next = 0;
		while (next < ring.size() && ring[next].first <= angle)
			next++;
		const size_t b = next % ring.size(), a = (next + ring.size() - 1) % ring.size();
		double span = ring[b].first - ring[a].first, at = angle - ring[a].first;
		if (span <= 0)
			span += 360;
		if (at < 0)
			at += 360;
		if (span < 180)
		{
			// Solve for the two speakers whose directions add up to the source's.
			const double s = span * M_PI / 180, t = at * M_PI / 180;
			g[a] = std::sin(s - t) / std::sin(s);
			g[b] = std::sin(t) / std::sin(s);
		}
		else
			g[at * 2 < span ? a : b] = 1;		// nobody is there: the nearer edge
	}
	double power = 0;
	for (double v : g)
		power += v * v;
	for (size_t i = 0; i < ring.size(); i++)
		(*gains)[ring[i].second] = g[i] / std::sqrt(power) * p.mGainScale;
	return noErr;
}

static OSStatus balanceFade(const AudioBalanceFade& b, std::vector<Float32>* gains)
{
	std::vector<UInt32> labels;
	if (const OSStatus err = labelsForLayout(b.mChannelLayout, &labels))
		return err;
	if (!(std::fabs(b.mLeftRightBalance) <= 1) || !(std::fabs(b.mBackFrontFade) <= 1) || b.mType > kAudioBalanceFadeType_EqualPower)
		return kAudio_ParamError;
	// For each axis, the gain on its negative and positive sides.
	const auto sides = [&](double v, double* out) {
		if (b.mType == kAudioBalanceFadeType_EqualPower)
			out[0] = std::cos((v + 1) * M_PI / 4), out[1] = std::sin((v + 1) * M_PI / 4);
		else
			out[0] = std::min(1.0, 1 - v), out[1] = std::min(1.0, 1 + v);
	};
	double x[2], y[2];
	sides(b.mLeftRightBalance, x);
	sides(b.mBackFrontFade, y);
	for (UInt32 label : labels)
	{
		double a, gain = 1;
		static const std::map<UInt32, double> above = { { Vhl, -30 }, { Vhc, 0 }, { Vhr, 30 }, { Tbl, -150 }, { Tbc, 180 }, { Tbr, 150 }, { Ts, 180 } };
		if (azimuth(label, &a) || (above.count(label) && (a = above.at(label), true)))
		{
			const bool side = a != 0 && std::fabs(a) != 180;
			if (side)
				gain *= x[a > 0];
			gain *= y[std::fabs(a) < 90];
		}
		gains->push_back(gain);
	}
	return noErr;
}

// Where a channel's sound goes when the output does not have that channel, best
// first; -3 dB per shared channel as in ITU-R BS.775. What has no entry is dropped.
typedef std::vector<std::pair<UInt32, Float32>> Route;
static const std::vector<Route>& alternatives(UInt32 label)
{
	static const Float32 h = M_SQRT1_2;
	enum : UInt32 { HpL = kAudioChannelLabel_HeadphonesLeft, HpR = kAudioChannelLabel_HeadphonesRight };
	static const std::map<UInt32, std::vector<Route>> table = {
		{ Mono, { { { C, 1 } }, { { L, h }, { R, h } }, { { HpL, h }, { HpR, h } } } }, { C, { { { Mono, 1 } }, { { L, h }, { R, h } }, { { HpL, h }, { HpR, h } } } },
		{ L, { { { HpL, 1 } }, { { Lt, 1 } }, { { C, h } }, { { Mono, h } } } }, { R, { { { HpR, 1 } }, { { Rt, 1 } }, { { C, h } }, { { Mono, h } } } },
		{ HpL, { { { L, 1 } } } }, { HpR, { { { R, 1 } } } }, { Lt, { { { L, 1 } } } }, { Rt, { { { R, 1 } } } },
		{ Ls, { { { Rls, 1 } }, { { Lsd, 1 } }, { { Cs, h } }, { { L, h } } } }, { Rs, { { { Rrs, 1 } }, { { Rsd, 1 } }, { { Cs, h } }, { { R, h } } } },
		{ Rls, { { { Ls, 1 } }, { { Cs, h } }, { { L, h } } } }, { Rrs, { { { Rs, 1 } }, { { Cs, h } }, { { R, h } } } },
		{ Cs, { { { Rls, h }, { Rrs, h } }, { { Ls, h }, { Rs, h } }, { { L, 0.5 }, { R, 0.5 } } } }, { Csd, { { { Cs, 1 } } } },
		{ Lsd, { { { Ls, 1 } }, { { L, h } } } }, { Rsd, { { { Rs, 1 } }, { { R, h } } } }, { Lw, { { { L, 1 } } } }, { Rw, { { { R, 1 } } } }, { Lc, { { { L, 1 } } } }, { Rc, { { { R, 1 } } } },
		{ Vhl, { { { L, h } } } }, { Vhr, { { { R, h } } } }, { Vhc, { { { C, h } } } }, { Ts, { { { Cs, 1 } } } }, { Tbl, { { { Rls, h } } } }, { Tbr, { { { Rrs, h } } } }, { Tbc, { { { Cs, h } } } },
		{ LFE, { { { LFE2, 1 } } } }, { LFE2, { { { LFE, 1 } } } },
	};
	static const std::vector<Route> none;
	const auto it = table.find(label);
	return it == table.end() ? none : it->second;
}

static void route(UInt32 label, Float32 gain, const std::vector<UInt32>& out, Float32* row, int depth = 0)
{
	const auto present = [&](UInt32 l) { return std::find(out.begin(), out.end(), l) != out.end(); };
	if (present(label))
	{
		row[std::find(out.begin(), out.end(), label) - out.begin()] += gain;
		return;
	}
	const auto& all = alternatives(label);
	if (all.empty() || depth == 4)
		return;
	const Route* chosen = &all.back();
	for (const Route& r : all)
		if (std::all_of(r.begin(), r.end(), [&](const auto& t) { return present(t.first); }))
		{
			chosen = &r;
			break;
		}
	for (const auto& t : *chosen)
		route(t.first, gain * t.second, out, row, depth + 1);
}

// ---------------------------------------------------------------- formats

static OSStatus completeFormat(const void* cookie, UInt32 cookieSize, AudioStreamBasicDescription* f)
{
	if (f->mFormatID == kAudioFormatLinearPCM)
	{
		if (!f->mFramesPerPacket)
			f->mFramesPerPacket = 1;
		if (!f->mBytesPerFrame)
			f->mBytesPerFrame = (f->mBitsPerChannel + 7) / 8 * (f->mFormatFlags & kAudioFormatFlagIsNonInterleaved ? 1 : f->mChannelsPerFrame);
		if (!f->mBytesPerPacket)
			f->mBytesPerPacket = f->mBytesPerFrame * f->mFramesPerPacket;
		return noErr;
	}
	if (f->mFormatID == kAudioFormatULaw || f->mFormatID == kAudioFormatALaw)
	{
		f->mFramesPerPacket = 1;
		f->mBitsPerChannel = 8;
		f->mBytesPerFrame = f->mBytesPerPacket = f->mChannelsPerFrame;
		return noErr;
	}
	const CodecInfo* codec = codecForFormat(f->mFormatID);
	if (!codec)
		return kAudioFormatUnsupportedDataFormatError;
	const auto* c = static_cast<const uint8_t*>(cookie);
	const uint8_t* config;
	size_t n;
	if (f->mFormatID == kAudioFormatAppleLossless && cookieSize >= 24)
	{
		f->mFramesPerPacket = big(c, 4);
		f->mFormatFlags = c[5] <= 16 ? 1 : c[5] <= 20 ? 2 : c[5] <= 24 ? 3 : 4;
		f->mChannelsPerFrame = c[9];
		f->mSampleRate = big(c + 20, 4);
	}
	else if (codec->id == AV_CODEC_ID_AAC && cookieSize && configFromEsds(c, cookieSize, &config, &n) && n >= 2)
	{
		static const UInt32 rates[] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
		const UInt32 rate = (config[0] & 7) << 1 | config[1] >> 7, channels = config[1] >> 3 & 15;
		if (rate < 13)
			f->mSampleRate = rates[rate];
		if (channels)
			f->mChannelsPerFrame = channels == 7 ? 8 : channels;
		if (f->mFormatID == kAudioFormatMPEG4AAC)
			f->mFormatFlags = config[0] >> 3;
	}
	if (!f->mFramesPerPacket)
		f->mFramesPerPacket = codec->framesPerPacket;
	if (f->mFormatID == kAudioFormatAppleIMA4)
		f->mBytesPerPacket = 34 * f->mChannelsPerFrame;
	return noErr;
}

static std::string fourCC(UInt32 v)
{
	std::string s = "'";
	for (int i = 24; i >= 0; i -= 8)
		s += isprint(v >> i & 0xff) ? char(v >> i) : '.';
	return s + "'";
}

static std::string formatName(const AudioStreamBasicDescription& f)
{
	switch (f.mFormatID)
	{
		case kAudioFormatLinearPCM:
		{
			std::string s = "Linear PCM";
			if (!f.mBitsPerChannel)
				return s;
			s += ", " + std::to_string(f.mBitsPerChannel) + " bit";
			if (f.mBitsPerChannel > 8)
				s += f.mFormatFlags & kAudioFormatFlagIsBigEndian ? " big-endian" : " little-endian";
			return s + (f.mFormatFlags & kAudioFormatFlagIsFloat ? " floating point" : f.mFormatFlags & kAudioFormatFlagIsSignedInteger ? " signed integer" : " unsigned integer");
		}
		case kAudioFormatULaw: return "\u00b5Law 2:1";
		case kAudioFormatALaw: return "aLaw 2:1";
		case kAudioFormatMPEG4AAC: return "MPEG-4 AAC";
		case kAudioFormatMPEG4AAC_HE: return "MPEG-4 HE AAC";
		case kAudioFormatMPEG4AAC_HE_V2: return "MPEG-4 HE AAC v2";
		case kAudioFormatAppleLossless: return "Apple Lossless";
		case kAudioFormatMPEGLayer3: return "MPEG Layer 3";
		case kAudioFormatMPEGLayer2: return "MPEG Layer 2";
		case kAudioFormatMPEGLayer1: return "MPEG Layer 1";
		case kAudioFormatAppleIMA4: return "IMA 4:1";
		case kAudioFormatFLAC: return "FLAC";
		case kAudioFormatOpus: return "Opus";
		case kAudioFormatAC3: return "AC-3";
		case kAudioFormatEnhancedAC3: return "Enhanced AC-3";
		case kAudioFormatAMR: return "AMR Narrowband";
		case kAudioFormatMicrosoftGSM: return "Microsoft GSM 6.10";
	}
	return fourCC(f.mFormatID);
}

// Whether a converter between linear sound and the format can really be made.
static bool canConvert(UInt32 format, bool encode, double rate, UInt32 channels)
{
	const AudioStreamBasicDescription pcm = { rate, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, 4 * channels, 1, 4 * channels, channels, 32, 0 };
	AudioStreamBasicDescription coded = { rate, format, 0, 0, 0, 0, channels, 0, 0 };
	if (completeFormat(nullptr, 0, &coded))
		return false;
	AudioConverterRef c;
	if (encode ? AudioConverterNew(&pcm, &coded, &c) : AudioConverterNew(&coded, &pcm, &c))
		return false;
	AudioConverterDispose(c);
	return true;
}

static std::vector<UInt32> formatIDs(bool encode)
{
	std::vector<UInt32> ids = { kAudioFormatLinearPCM, kAudioFormatULaw, kAudioFormatALaw };
	for (size_t i = 0; i < kCodecCount; i++)
	{
		const bool narrow = kCodecs[i].format == kAudioFormatAMR || kCodecs[i].format == kAudioFormatMicrosoftGSM;
		if (canConvert(kCodecs[i].format, encode, narrow ? 8000 : 48000, narrow ? 1 : 2))
			ids.push_back(kCodecs[i].format);
	}
	return ids;
}

// ---------------------------------------------------------------- ID3

static File* tagFile(std::pair<const uint8_t*, UInt32>* data, File* f)
{
	f->client = data;
	f->readProc = [](void* p, SInt64 at, UInt32 n, void* to, UInt32* got) {
		const auto* d = static_cast<const std::pair<const uint8_t*, UInt32>*>(p);
		*got = at < d->second ? std::min<SInt64>(n, d->second - at) : 0;
		memcpy(to, d->first + (*got ? at : 0), *got);
		return OSStatus(noErr);
	};
	f->getSize = [](void* p) { return SInt64(static_cast<const std::pair<const uint8_t*, UInt32>*>(p)->second); };
	return f;
}

// ---------------------------------------------------------------- properties

namespace {

// A property's value: bytes, or one Core Foundation object made on demand.
struct Value
{
	std::vector<uint8_t> bytes;
	CFTypeRef object = nullptr;
	bool isObject = false;
	template <typename T> OSStatus put(const T* p, size_t n) { bytes.assign(reinterpret_cast<const uint8_t*>(p), reinterpret_cast<const uint8_t*>(p + n)); return noErr; }
	template <typename T> OSStatus put(const std::vector<T>& v) { return put(v.data(), v.size()); }
	OSStatus number(UInt32 v) { return put(&v, 1); }
	OSStatus string(const std::string& s) { isObject = true; object = CFStringCreateWithCString(nullptr, s.c_str(), kCFStringEncodingUTF8); return noErr; }
};

}

static OSStatus evaluate(UInt32 id, UInt32 size, const void* specifier, const void* given, UInt32 givenSize, Value* out)
{
	// Checked reads of the specifier.
	const auto as = [&](auto* to) { if (size < sizeof *to || !specifier) return false; memcpy(to, specifier, sizeof *to); return true; };
	const auto* layout = static_cast<const AudioChannelLayout*>(specifier);
	std::vector<UInt32> labels, more;
	std::vector<Float32> gains;
	AudioStreamBasicDescription f = {};
	UInt32 number = 0;
	OSStatus err = noErr;
	switch (id)
	{
		case kAudioFormatProperty_FormatInfo:
			// The format to complete is in the output buffer; the specifier is its cookie.
			if (!given)
				return out->put(&f, 1);
			if (givenSize < sizeof f)
				return kAudioFormatBadPropertySizeError;
			memcpy(&f, given, sizeof f);
			err = completeFormat(specifier, specifier ? size : 0, &f);
			return err ? err : out->put(&f, 1);
		case kAudioFormatProperty_FormatName:
			return as(&f) ? out->string(formatName(f)) : OSStatus(kAudioFormatBadSpecifierSizeError);
		case kAudioFormatProperty_EncodeFormatIDs: return out->put(formatIDs(true));
		case kAudioFormatProperty_DecodeFormatIDs: return out->put(formatIDs(false));
		case kAudioFormatProperty_FormatList: case kAudioFormatProperty_OutputFormatList:
		{
			AudioFormatInfo info;
			if (!as(&info))
				return kAudioFormatBadSpecifierSizeError;
			if ((err = completeFormat(info.mMagicCookie, info.mMagicCookie ? info.mMagicCookieSize : 0, &info.mASBD)))
				return err;
			const AudioFormatListItem item = { info.mASBD, info.mASBD.mChannelsPerFrame == 1 ? UInt32(kAudioChannelLayoutTag_Mono) : info.mASBD.mChannelsPerFrame == 2 ? UInt32(kAudioChannelLayoutTag_Stereo)
				: UInt32(kAudioChannelLayoutTag_DiscreteInOrder) | info.mASBD.mChannelsPerFrame };
			return out->put(&item, 1);
		}
		case kAudioFormatProperty_FirstPlayableFormatFromList:
		{
			const auto* items = static_cast<const AudioFormatListItem*>(specifier);
			if (!items || !size || size % sizeof *items)
				return kAudioFormatBadSpecifierSizeError;
			for (UInt32 i = 0; i < size / sizeof *items; i++)
				if (items[i].mASBD.mFormatID == kAudioFormatLinearPCM || canConvert(items[i].mASBD.mFormatID, false, items[i].mASBD.mSampleRate, items[i].mASBD.mChannelsPerFrame))
					return out->number(i);
			return kAudioFormatUnsupportedDataFormatError;
		}
		case kAudioFormatProperty_ASBDFromESDS: case kAudioFormatProperty_ChannelLayoutFromESDS:
		{
			const uint8_t* config;
			size_t n;
			if (!specifier || !configFromEsds(static_cast<const uint8_t*>(specifier), size, &config, &n))
				return kAudioFormatUnsupportedDataFormatError;
			f.mFormatID = kAudioFormatMPEG4AAC;
			if ((err = completeFormat(specifier, size, &f)))
				return err;
			if (id == kAudioFormatProperty_ASBDFromESDS)
				return out->put(&f, 1);
			static const UInt32 tags[] = { 0, kAudioChannelLayoutTag_Mono, kAudioChannelLayoutTag_Stereo, kAudioChannelLayoutTag_AAC_3_0, kAudioChannelLayoutTag_AAC_4_0,
				kAudioChannelLayoutTag_AAC_5_0, kAudioChannelLayoutTag_AAC_5_1, 0, kAudioChannelLayoutTag_AAC_7_1 };
			AudioChannelLayout l = {};
			l.mChannelLayoutTag = f.mChannelsPerFrame < 9 ? tags[f.mChannelsPerFrame] : 0;
			return l.mChannelLayoutTag ? out->put(reinterpret_cast<const uint8_t*>(&l), kLayoutHeader) : OSStatus(kAudioFormatUnsupportedDataFormatError);
		}
		case kAudioFormatProperty_FormatIsVBR: case kAudioFormatProperty_FormatIsExternallyFramed: case kAudioFormatProperty_FormatIsEncrypted:
			if (!as(&f))
				return kAudioFormatBadSpecifierSizeError;
			if (id == kAudioFormatProperty_FormatIsEncrypted)
				return out->number(0);
			if (!f.mBytesPerPacket || !f.mFramesPerPacket)
				if ((err = completeFormat(nullptr, 0, &f)))
					return err;
			return out->number(!f.mBytesPerPacket || !f.mFramesPerPacket);
		case kAudioFormatProperty_Encoders: case kAudioFormatProperty_Decoders:
		{
			if (!as(&number))
				return kAudioFormatBadSpecifierSizeError;
			const bool encode = id == kAudioFormatProperty_Encoders;
			const auto ids = formatIDs(encode);
			if (std::find(ids.begin() + 1, ids.end(), number) == ids.end())
				return kAudioFormatUnsupportedDataFormatError;
			const AudioClassDescription c = { encode ? UInt32(kAudioEncoderComponentType) : UInt32(kAudioDecoderComponentType), number, 'Darl' };
			return out->put(&c, 1);
		}
		case kAudioFormatProperty_AvailableEncodeBitRates:
		{
			if (!as(&number))
				return kAudioFormatBadSpecifierSizeError;
			AudioStreamBasicDescription coded = { 48000, number, 0, 0, 0, 0, 2, 0, 0 };
			if ((err = completeFormat(nullptr, 0, &coded)))
				return err;
			const AudioStreamBasicDescription pcm = { 48000, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, 8, 1, 8, 2, 32, 0 };
			AudioConverterRef c;
			if ((err = AudioConverterNew(&pcm, &coded, &c)))
				return kAudioFormatUnsupportedDataFormatError;
			UInt32 n = 0;
			err = AudioConverterGetPropertyInfo(c, kAudioConverterAvailableEncodeBitRates, &n, nullptr);
			out->bytes.resize(n);
			if (!err)
				err = AudioConverterGetProperty(c, kAudioConverterAvailableEncodeBitRates, &n, out->bytes.data());
			AudioConverterDispose(c);
			return err ? OSStatus(kAudioFormatUnsupportedPropertyError) : OSStatus(noErr);
		}
		case kAudioFormatProperty_AvailableEncodeSampleRates:
		{
			if (!as(&number))
				return kAudioFormatBadSpecifierSizeError;
			std::vector<AudioValueRange> rates;
			for (double r : { 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 176400, 192000 })
				if (canConvert(number, true, r, 1))
					rates.push_back({ r, r });
			return rates.empty() ? OSStatus(kAudioFormatUnsupportedDataFormatError) : out->put(rates);
		}
		case kAudioFormatProperty_AvailableEncodeNumberChannels: case kAudioFormatProperty_AvailableEncodeChannelLayoutTags:
		{
			if (id == kAudioFormatProperty_AvailableEncodeNumberChannels ? !as(&number) : !as(&f))
				return kAudioFormatBadSpecifierSizeError;
			if (id == kAudioFormatProperty_AvailableEncodeChannelLayoutTags)
			{
				if (!canConvert(f.mFormatID, true, f.mSampleRate ? f.mSampleRate : 48000, f.mChannelsPerFrame))
					return kAudioFormatUnsupportedDataFormatError;
				static const UInt32 tags[] = { kAudioChannelLayoutTag_Mono, kAudioChannelLayoutTag_Stereo, kAudioChannelLayoutTag_AAC_3_0, kAudioChannelLayoutTag_AAC_4_0,
					kAudioChannelLayoutTag_AAC_5_0, kAudioChannelLayoutTag_AAC_5_1, 0, kAudioChannelLayoutTag_AAC_7_1 };
				number = f.mChannelsPerFrame <= 8 ? tags[f.mChannelsPerFrame - 1] : 0;
				return number ? out->number(number) : OSStatus(kAudioFormatUnsupportedDataFormatError);
			}
			for (UInt32 n = 1; n <= 8; n++)
				if (canConvert(number, true, 48000, n) || canConvert(number, true, 8000, n))
					more.push_back(n);
			return more.empty() ? OSStatus(kAudioFormatUnsupportedDataFormatError) : out->put(more);
		}
		case kAudioFormatProperty_ASBDFromMPEGPacket:
		{
			std::pair<const uint8_t*, UInt32> data(static_cast<const uint8_t*>(specifier), size);
			File file;
			if (!specifier || tagFile(&data, &file)->open(kAudioFileMP3Type) || file.type == kAudioFileAAC_ADTSType)
				return kAudioFormatUnsupportedDataFormatError;
			return out->put(&file.format, 1);
		}

		case kAudioFormatProperty_NumberOfChannelsForLayout:
			err = labelsForLayout(layout, size, &labels);
			return err ? err : out->number(labels.size());
		case kAudioFormatProperty_ValidateChannelLayout:
			if (!(err = labelsForLayout(layout, size, &labels)))
				out->bytes.clear();
			return err;
		case kAudioFormatProperty_BitmapForLayoutTag:
			if (!as(&number))
				return kAudioFormatBadSpecifierSizeError;
			if (!labelsForTag(number, &labels))
				return kAudioFormatUnsupportedDataFormatError;
			if (number == kAudioChannelLayoutTag_Mono)
				labels = { C };
			number = 0;
			for (size_t i = 0; i < labels.size(); i++)
			{
				// A bitmap can only say channels in ascending order.
				if (!labels[i] || labels[i] > 18 || (i && labels[i] < labels[i - 1]))
					return kAudioFormatUnsupportedDataFormatError;
				number |= 1u << (labels[i] - 1);
			}
			return out->number(number);
		case kAudioFormatProperty_ChannelLayoutForTag:
			if (!as(&number))
				return kAudioFormatBadSpecifierSizeError;
			return labelsForTag(number, &labels) ? out->put(describe(labels)) : OSStatus(kAudioFormatUnsupportedDataFormatError);
		case kAudioFormatProperty_ChannelLayoutForBitmap:
		{
			AudioChannelLayout l = {};
			if (!as(&l.mChannelBitmap))
				return kAudioFormatBadSpecifierSizeError;
			l.mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelBitmap;
			err = labelsForLayout(&l, sizeof l, &labels);
			return err ? err : out->put(describe(labels));
		}
		case kAudioFormatProperty_TagForChannelLayout:
			if ((err = labelsForLayout(layout, size, &labels)))
				return err;
			if (layout->mChannelLayoutTag != kAudioChannelLayoutTag_UseChannelBitmap && layout->mChannelLayoutTag != kAudioChannelLayoutTag_UseChannelDescriptions)
				return out->number(layout->mChannelLayoutTag);
			if (labels.size() == 1 && labels[0] == C)
				labels[0] = Mono;
			if (const TagLayout* t = tagForLabels(labels))
				return out->number(t->tag);
			return kAudioFormatUnsupportedDataFormatError;
		case kAudioFormatProperty_ChannelLayoutName: case kAudioFormatProperty_ChannelLayoutSimpleName:
			err = labelsForLayout(layout, size, &labels);
			return err ? err : out->string(layoutName(labels, layout->mChannelLayoutTag, id == kAudioFormatProperty_ChannelLayoutSimpleName));
		case kAudioFormatProperty_ChannelName: case kAudioFormatProperty_ChannelShortName:
		{
			AudioChannelDescription d;
			return as(&d) ? out->string(labelName(d.mChannelLabel, id == kAudioFormatProperty_ChannelShortName)) : OSStatus(kAudioFormatBadSpecifierSizeError);
		}
		case kAudioFormatProperty_TagsForNumberOfChannels:
			if (!as(&number))
				return kAudioFormatBadSpecifierSizeError;
			if (!number || number > kMostChannels)
				return kAudio_ParamError;
			for (const TagLayout& t : tagLayouts())
				if (t.labels.size() == number)
					more.push_back(t.tag);
			more.push_back(kAudioChannelLayoutTag_DiscreteInOrder | number);
			return out->put(more);
		case kAudioFormatProperty_ChannelMap: case kAudioFormatProperty_MatrixMixMap: case kAudioFormatProperty_AreChannelLayoutsEquivalent:
		{
			const AudioChannelLayout* pair[2];
			if (!as(&pair))
				return kAudioFormatBadSpecifierSizeError;
			if ((err = labelsForLayout(pair[0], &labels)) || (err = labelsForLayout(pair[1], &more)))
				return err;
			if (id == kAudioFormatProperty_AreChannelLayoutsEquivalent)
				return out->number(labels == more);
			if (id == kAudioFormatProperty_MatrixMixMap)
			{
				gains.resize(labels.size() * more.size());
				for (size_t i = 0; i < labels.size(); i++)
					route(labels[i], 1, more, &gains[i * more.size()]);
				return out->put(gains);
			}
			std::vector<SInt32> map;
			for (UInt32 l : more)
			{
				auto it = std::find(labels.begin(), labels.end(), l);
				if (it == labels.end() && (l == C || l == Mono))
					it = std::find(labels.begin(), labels.end(), l == C ? Mono : C);
				map.push_back(it == labels.end() ? -1 : it - labels.begin());
			}
			return out->put(map);
		}
		case kAudioFormatProperty_ChannelLayoutHash:
			// Equivalent layouts must agree.
			if ((err = labelsForLayout(layout, size, &labels)))
				return err;
			number = 2166136261u;
			for (UInt32 l : labels)
				number = (number ^ l) * 16777619u;
			return out->number(number);
		case kAudioFormatProperty_PanningMatrix:
		{
			AudioPanningInfo p;
			if (!as(&p))
				return kAudioFormatBadSpecifierSizeError;
			err = pan(p, &gains);
			return err ? err : out->put(gains);
		}
		case kAudioFormatProperty_BalanceFade:
		{
			AudioBalanceFade b;
			if (!as(&b))
				return kAudioFormatBadSpecifierSizeError;
			err = balanceFade(b, &gains);
			return err ? err : out->put(gains);
		}

		case kAudioFormatProperty_ID3TagSize:
		{
			// Ten bytes are enough to know it.
			const auto* p = static_cast<const uint8_t*>(specifier);
			if (!p || size < 10)
				return kAudioFormatBadSpecifierSizeError;
			std::pair<const uint8_t*, UInt32> data(p, 10);
			File file;
			number = tagFile(&data, &file)->parseID3();
			return number ? out->number(number) : OSStatus(kAudioFormatUnsupportedDataFormatError);
		}
		case kAudioFormatProperty_ID3TagToDictionary:
		{
			std::pair<const uint8_t*, UInt32> data(static_cast<const uint8_t*>(specifier), size);
			File file;
			if (!specifier || !tagFile(&data, &file)->parseID3())
				return kAudioFormatUnsupportedDataFormatError;
			CFMutableDictionaryRef d = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
			for (const auto& i : file.info)
			{
				CFStringRef k = CFStringCreateWithCString(nullptr, i.first.c_str(), kCFStringEncodingUTF8), v = CFStringCreateWithCString(nullptr, i.second.c_str(), kCFStringEncodingUTF8);
				if (k && v)
					CFDictionarySetValue(d, k, v);
				if (k)
					CFRelease(k);
				if (v)
					CFRelease(v);
			}
			out->isObject = true;
			out->object = d;
			return noErr;
		}
	}
	return kAudioFormatUnsupportedPropertyError;
}

OSStatus AudioFormatGetPropertyInfo(AudioFormatPropertyID id, UInt32 specifierSize, const void* specifier, UInt32* size)
{
	if (!size)
		return kAudio_ParamError;
	Value v;
	const OSStatus err = evaluate(id, specifierSize, specifier, nullptr, 0, &v);
	*size = err ? 0 : v.isObject ? sizeof(CFTypeRef) : v.bytes.size();
	if (v.object)
		CFRelease(v.object);
	return err;
}

OSStatus AudioFormatGetProperty(AudioFormatPropertyID id, UInt32 specifierSize, const void* specifier, UInt32* size, void* out)
{
	if (id == kAudioFormatProperty_FormatInfo && (!size || !out))
		return kAudio_ParamError;
	Value v;
	const OSStatus err = evaluate(id, specifierSize, specifier, out, size ? *size : 0, &v);
	if (err || (!size && !out))		// validation has no value
	{
		if (v.object)
			CFRelease(v.object);
		return err;
	}
	if (v.isObject)
	{
		if (!size || !out || *size < sizeof v.object)
		{
			if (v.object)
				CFRelease(v.object);
			return size && out ? OSStatus(kAudioFormatBadPropertySizeError) : OSStatus(kAudio_ParamError);
		}
		memcpy(out, &v.object, sizeof v.object);
		*size = sizeof v.object;
		return noErr;
	}
	if (!size || !out)
		return kAudio_ParamError;
	if (*size < v.bytes.size())
		return kAudioFormatBadPropertySizeError;
	memcpy(out, v.bytes.data(), v.bytes.size());
	*size = v.bytes.size();
	return noErr;
}
