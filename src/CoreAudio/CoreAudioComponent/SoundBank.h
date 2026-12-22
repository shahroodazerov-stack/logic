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

#ifndef CAC_SOUNDBANK_H
#define CAC_SOUNDBANK_H
#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
#include <memory>
#include <string>
#include <vector>

// Generators as SoundFont 2.04 numbers and scales them (section 8.1). DLS articulations are
// converted to them: both formats measure time in cents of a second, pitch in cents and gain in
// tenths of a decibel.
enum Generator
{
	kModLfoToPitch = 5, kVibLfoToPitch, kModEnvToPitch, kFilterCutoff, kFilterQ, kModLfoToFilter, kModEnvToFilter,
	kModLfoToVolume = 13, kPan = 17, kModLfoDelay = 21, kModLfoFrequency, kVibLfoDelay, kVibLfoFrequency,
	kModEnvDelay = 25, kModEnvAttack, kModEnvHold, kModEnvDecay, kModEnvSustain, kModEnvRelease, kKeyToModEnvHold, kKeyToModEnvDecay,
	kVolEnvDelay = 33, kVolEnvAttack, kVolEnvHold, kVolEnvDecay, kVolEnvSustain, kVolEnvRelease, kKeyToVolEnvHold, kKeyToVolEnvDecay,
	kKeynum = 46, kVelocity, kAttenuation, kCoarseTune = 51, kFineTune, kSampleModes = 54, kScaleTuning = 56, kExclusiveClass,
	kRootKey = 58,
	kVelocityToVolEnvAttack = 59, kVelocityToModEnvAttack = 60,		// ours: unused by SoundFont, for DLS
	kGeneratorCount
};

struct Sample
{
	std::vector<Float32> data;
	Float64 rate = 44100;
};

enum LoopMode { kNoLoop, kLoop, kLoopUntilRelease };

struct Region
{
	UInt8 keyLow = 0, keyHigh = 127, velocityLow = 0, velocityHigh = 127;
	Float32 gen[kGeneratorCount];
	std::shared_ptr<const Sample> sample;
	UInt32 start = 0, end = 0, loopStart = 0, loopEnd = 0;
	LoopMode loop = kNoLoop;
	Region();
};

struct Program
{
	UInt8 msb = 0, lsb = 0, number = 0;
	bool drums = false;
	std::string name;
	std::vector<Region> regions;
};

struct SoundBank
{
	std::string name;
	std::vector<Program> programs;

	// The program that MIDI bank select and program change ask for. Falls back to the plain
	// variation of the same number, then for drums to the standard kit.
	const Program* find(UInt8 msb, UInt8 lsb, UInt8 number, bool drums) const;
	const Program* exact(UInt8 msb, UInt8 lsb, UInt8 number) const;

	// All return noErr or kAudioUnitErr_*, and never trust what is in a file.
	// `only`, if given, limits what is loaded to one program.
	struct Choice { UInt8 msb, lsb, number; };
	static OSStatus parse(const std::vector<UInt8>& file, const Choice* only, std::shared_ptr<SoundBank>& out);
	static OSStatus load(const std::string& path, const Choice* only, std::shared_ptr<SoundBank>& out);
	static OSStatus loadAudioFiles(const std::vector<std::string>& paths, std::shared_ptr<SoundBank>& out);
	static std::shared_ptr<SoundBank> sine();
};

#endif
