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

// Audio Unit validation tool: auval [-a | -v type subtype manufacturer]
#include "../AudioToolbox/AudioComponentValidation.h"
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static std::string codeString(OSType code)
{
	std::string rv;
	for (int shift = 24; shift >= 0; shift -= 8)
	{
		const char c = char(code >> shift);
		rv += c >= ' ' && c < 0x7f ? c : '?';
	}
	return rv;
}

static bool parseCode(const char* text, bool hex, OSType* code)
{
	if (hex)
	{
		char* end;
		*code = OSType(strtoul(text, &end, 16));
		return *text && !*end;
	}
	// Shorter codes are padded, as in "def "
	const size_t length = strlen(text);
	*code = 0;
	for (size_t i = 0; i < 4; i++)
		*code = *code << 8 | UInt8(i < length ? text[i] : ' ');
	return length > 0 && length <= 4;
}

static void list()
{
	AudioComponentDescription any = {};
	for (AudioComponent c = nullptr; (c = AudioComponentFindNext(c, &any)) != nullptr;)
	{
		AudioComponentDescription desc;
		CFStringRef name = nullptr;
		char buffer[256] = "";
		if (AudioComponentGetDescription(c, &desc) != noErr)
			continue;
		if (AudioComponentCopyName(c, &name) == noErr && name)
		{
			CFStringGetCString(name, buffer, sizeof(buffer), kCFStringEncodingUTF8);
			CFRelease(name);
		}
		printf("%s %s %s  -  %s\n", codeString(desc.componentType).c_str(), codeString(desc.componentSubType).c_str(),
			codeString(desc.componentManufacturer).c_str(), buffer);
	}
}

static void report(bool passed, const char* line)
{
	printf("%s %s\n", passed ? "PASS" : "FAIL", line);
}

int main(int argc, char** argv)
{
	if (argc == 2 && strcmp(argv[1], "-a") == 0)
	{
		list();
		return 0;
	}

	// -x is -v with hexadecimal codes, for codes that are not printable
	const bool hex = argc == 5 && strcmp(argv[1], "-x") == 0;
	AudioComponentDescription desc = {};
	if (argc != 5 || (!hex && strcmp(argv[1], "-v") != 0) || !parseCode(argv[2], hex, &desc.componentType)
		|| !parseCode(argv[3], hex, &desc.componentSubType) || !parseCode(argv[4], hex, &desc.componentManufacturer))
	{
		fprintf(stderr, "usage: auval -a\n       auval -v type subtype manufacturer\n");
		return 64;
	}

	AudioComponent component = AudioComponentFindNext(nullptr, &desc);
	if (!component)
	{
		fprintf(stderr, "auval: no such component\n");
		return 65;
	}

	switch (ValidateAudioUnit(component, report))
	{
		case kAudioComponentValidationResult_Passed:
			puts("AU VALIDATION SUCCEEDED.");
			return 0;
		case kAudioComponentValidationResult_UnauthorizedError_Open:
			puts("AU VALIDATION FAILED: not authorized.");
			return 2;
		case kAudioComponentValidationResult_UnauthorizedError_Init:
			puts("AU VALIDATION FAILED: not authorized to initialize.");
			return 3;
		default:
			puts("AU VALIDATION FAILED.");
			return 1;
	}
}
